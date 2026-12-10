#include "ProcessJob.h"
#include <QProcess>
#include <memory>
#include <vector>
#include <windows.h>

namespace{
struct JobLaunch{
    HANDLE job=nullptr;
    std::vector<unsigned char> attributeBuffer;
    LPPROC_THREAD_ATTRIBUTE_LIST attributes=nullptr;
    STARTUPINFOEXW startup{};
    ~JobLaunch(){
        if(attributes)DeleteProcThreadAttributeList(attributes);
        // JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE: closing the last handle ends any process still in the job.
        if(job)CloseHandle(job);
    }
};

QString windowsError(const char *step){
    return QString("%1 failed (Windows error %2)").arg(QString::fromLatin1(step)).arg(GetLastError());
}
}

bool confineToJob(QProcess *process,const ProcessJobLimits &limits,QString &error){
    auto launch=std::make_shared<JobLaunch>();
    launch->job=CreateJobObjectW(nullptr,nullptr);
    if(!launch->job){error=windowsError("CreateJobObject");return false;}

    JOBOBJECT_EXTENDED_LIMIT_INFORMATION info{};
    auto &basic=info.BasicLimitInformation;
    basic.LimitFlags=JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE|JOB_OBJECT_LIMIT_DIE_ON_UNHANDLED_EXCEPTION;
    if(limits.memoryBytes>0){
        basic.LimitFlags|=JOB_OBJECT_LIMIT_JOB_MEMORY;
        info.JobMemoryLimit=SIZE_T(limits.memoryBytes);
    }
    if(limits.cpuSeconds>0){
        basic.LimitFlags|=JOB_OBJECT_LIMIT_JOB_TIME;
        basic.PerJobUserTimeLimit.QuadPart=limits.cpuSeconds*10000000LL;
    }
    if(limits.activeProcesses>0){
        basic.LimitFlags|=JOB_OBJECT_LIMIT_ACTIVE_PROCESS;
        basic.ActiveProcessLimit=DWORD(limits.activeProcesses);
    }
    if(!SetInformationJobObject(launch->job,JobObjectExtendedLimitInformation,&info,sizeof(info))){
        error=windowsError("SetInformationJobObject (limits)");return false;
    }
    if(limits.cpuSeconds>0){
        // Terminate every process of the job when the CPU-time limit is exceeded.
        JOBOBJECT_END_OF_JOB_TIME_INFORMATION end{JOB_OBJECT_TERMINATE_AT_END_OF_JOB};
        if(!SetInformationJobObject(launch->job,JobObjectEndOfJobTimeInformation,&end,sizeof(end))){
            error=windowsError("SetInformationJobObject (end of job time)");return false;
        }
    }
    JOBOBJECT_BASIC_UI_RESTRICTIONS ui{JOB_OBJECT_UILIMIT_DESKTOP|JOB_OBJECT_UILIMIT_DISPLAYSETTINGS|
        JOB_OBJECT_UILIMIT_EXITWINDOWS|JOB_OBJECT_UILIMIT_GLOBALATOMS|JOB_OBJECT_UILIMIT_HANDLES|
        JOB_OBJECT_UILIMIT_READCLIPBOARD|JOB_OBJECT_UILIMIT_WRITECLIPBOARD|JOB_OBJECT_UILIMIT_SYSTEMPARAMETERS};
    if(!SetInformationJobObject(launch->job,JobObjectBasicUIRestrictions,&ui,sizeof(ui))){
        error=windowsError("SetInformationJobObject (UI restrictions)");return false;
    }

    SIZE_T size=0;
    InitializeProcThreadAttributeList(nullptr,1,0,&size);
    launch->attributeBuffer.resize(size);
    auto list=reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(launch->attributeBuffer.data());
    if(!InitializeProcThreadAttributeList(list,1,0,&size)){error=windowsError("InitializeProcThreadAttributeList");return false;}
    launch->attributes=list;
    if(!UpdateProcThreadAttribute(list,0,PROC_THREAD_ATTRIBUTE_JOB_LIST,&launch->job,sizeof(HANDLE),nullptr,nullptr)){
        error=windowsError("UpdateProcThreadAttribute");return false;
    }

    process->setCreateProcessArgumentsModifier([launch](QProcess::CreateProcessArguments *args){
        launch->startup.StartupInfo=*args->startupInfo;
        launch->startup.StartupInfo.cb=sizeof(STARTUPINFOEXW);
        launch->startup.lpAttributeList=launch->attributes;
        args->startupInfo=&launch->startup.StartupInfo;
        args->flags|=EXTENDED_STARTUPINFO_PRESENT;
    });
    // Defense in depth: a process that is not in the job is not allowed to run.
    QObject::connect(process,&QProcess::started,process,[process,launch]{
        BOOL inside=FALSE;
        HANDLE handle=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,DWORD(process->processId()));
        const bool confined=handle && IsProcessInJob(handle,launch->job,&inside) && inside;
        if(handle)CloseHandle(handle);
        if(!confined)process->kill();
    });
    // The tool's main process has ended: end whatever it left running.
    QObject::connect(process,&QProcess::finished,process,[launch]{TerminateJobObject(launch->job,0);});
    return true;
}

QString processJobExitNote(int exitCode){
    // Windows ends the job with STATUS_QUOTA_EXCEEDED (observed) or ERROR_NOT_ENOUGH_QUOTA (documented).
    if(DWORD(exitCode)==0xC0000044 || DWORD(exitCode)==DWORD(ERROR_NOT_ENOUGH_QUOTA))
        return "The process was stopped by the Manager's CPU-time limit.";
    if(DWORD(exitCode)==0xC0000017)   // STATUS_NO_MEMORY
        return "The process ran out of memory allowed by the Manager's process limits.";
    return {};
}
