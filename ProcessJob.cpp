#include "ProcessJob.h"
#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <memory>
#include <vector>
#include <windows.h>
#include <aclapi.h>
#include <sddl.h>
#include <userenv.h>

namespace{
struct JobLaunch{
    HANDLE job=nullptr;
    std::vector<unsigned char> attributeBuffer;
    LPPROC_THREAD_ATTRIBUTE_LIST attributes=nullptr;
    STARTUPINFOEXW startup{};
    PSID container=nullptr;                       // the AppContainer SID, or null without a container
    std::vector<std::vector<unsigned char>> capabilitySids;
    std::vector<SID_AND_ATTRIBUTES> capabilities;
    SECURITY_CAPABILITIES security{};
    ~JobLaunch(){
        if(container)FreeSid(container);
        if(attributes)DeleteProcThreadAttributeList(attributes);
        // JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE: closing the last handle ends any process still in the job.
        if(job)CloseHandle(job);
    }
};

QString windowsError(const char *step){
    return QString("%1 failed (Windows error %2)").arg(QString::fromLatin1(step)).arg(GetLastError());
}

const wchar_t containerName[]=L"AgentSwarmManager.PrivateTools";

// The SID of the Manager's AppContainer profile, created the first time. Free it with FreeSid.
PSID containerSid(QString &error){
    PSID sid=nullptr;
    const HRESULT created=CreateAppContainerProfile(containerName,L"AgentSwarmManager private tools",
        L"Private tools run by AgentSwarmManager",nullptr,0,&sid);
    if(SUCCEEDED(created))return sid;
    if(created!=HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS)){
        error=QString("CreateAppContainerProfile failed (0x%1)").arg(quint32(created),8,16,QChar('0'));return nullptr;
    }
    const HRESULT derived=DeriveAppContainerSidFromAppContainerName(containerName,&sid);
    if(FAILED(derived)){
        error=QString("DeriveAppContainerSidFromAppContainerName failed (0x%1)").arg(quint32(derived),8,16,QChar('0'));
        return nullptr;
    }
    return sid;
}

// Adds an allow entry for `sid` to the permissions of `path`, inherited by its content, unless one already covers it.
bool grantContainer(const QString &path,PSID sid,bool write,QString &error){
    const QFileInfo info(path);
    if(!info.exists()){error="Folder for the private tool not found: "+QDir::toNativeSeparators(path);return false;}
    const std::wstring name=QDir::toNativeSeparators(info.absoluteFilePath()).toStdWString();
    const DWORD mask=FILE_GENERIC_READ|FILE_GENERIC_EXECUTE|(write?FILE_GENERIC_WRITE|DELETE:0);
    const DWORD inherit=info.isDir()?(OBJECT_INHERIT_ACE|CONTAINER_INHERIT_ACE):0;
    PACL dacl=nullptr;
    PSECURITY_DESCRIPTOR descriptor=nullptr;
    DWORD status=GetNamedSecurityInfoW(name.c_str(),SE_FILE_OBJECT,DACL_SECURITY_INFORMATION,nullptr,nullptr,&dacl,nullptr,&descriptor);
    if(status!=ERROR_SUCCESS){error=QString("Reading the permissions of %1 failed (Windows error %2)").arg(path).arg(status);return false;}
    bool present=false;
    for(DWORD i=0;dacl && i<dacl->AceCount && !present;++i){
        ACE_HEADER *header=nullptr;
        if(!GetAce(dacl,i,reinterpret_cast<void **>(&header)) || header->AceType!=ACCESS_ALLOWED_ACE_TYPE)continue;
        auto ace=reinterpret_cast<ACCESS_ALLOWED_ACE *>(header);
        present=EqualSid(&ace->SidStart,sid) && (ace->Mask&mask)==mask && (header->AceFlags&inherit)==inherit &&
                !(header->AceFlags&INHERIT_ONLY_ACE);
    }
    if(present){LocalFree(descriptor);return true;}
    EXPLICIT_ACCESS_W entry{};
    entry.grfAccessPermissions=mask;
    entry.grfAccessMode=GRANT_ACCESS;
    entry.grfInheritance=info.isDir()?SUB_CONTAINERS_AND_OBJECTS_INHERIT:NO_INHERITANCE;
    entry.Trustee.TrusteeForm=TRUSTEE_IS_SID;
    entry.Trustee.TrusteeType=TRUSTEE_IS_WELL_KNOWN_GROUP;
    entry.Trustee.ptstrName=static_cast<LPWSTR>(sid);
    PACL updated=nullptr;
    status=SetEntriesInAclW(1,&entry,dacl,&updated);
    LocalFree(descriptor);
    if(status!=ERROR_SUCCESS){error=QString("Preparing the permissions of %1 failed (Windows error %2)").arg(path).arg(status);return false;}
    status=SetNamedSecurityInfoW(const_cast<LPWSTR>(name.c_str()),SE_FILE_OBJECT,DACL_SECURITY_INFORMATION,nullptr,nullptr,updated,nullptr);
    LocalFree(updated);
    if(status!=ERROR_SUCCESS){error=QString("Granting the private tool access to %1 failed (Windows error %2)").arg(path).arg(status);return false;}
    return true;
}

bool runsInAppContainer(HANDLE process){
    HANDLE token=nullptr;
    if(!OpenProcessToken(process,TOKEN_QUERY,&token))return false;
    DWORD isContainer=0,size=0;
    const bool ok=GetTokenInformation(token,TokenIsAppContainer,&isContainer,sizeof(isContainer),&size);
    CloseHandle(token);
    return ok && isContainer;
}
}

bool confineToJob(QProcess *process,const ProcessJobLimits &limits,QString &error,const AppContainerAccess *container){
    auto launch=std::make_shared<JobLaunch>();
    if(container){
        launch->container=containerSid(error);
        if(!launch->container)return false;
        for(const auto &path:container->writable)if(!grantContainer(path,launch->container,true,error))return false;
        for(const auto &path:container->readable)if(!grantContainer(path,launch->container,false,error))return false;
        if(container->network){
            for(const auto type:{WinCapabilityInternetClientSid,WinCapabilityPrivateNetworkClientServerSid}){
                std::vector<unsigned char> buffer(SECURITY_MAX_SID_SIZE);
                DWORD size=DWORD(buffer.size());
                if(!CreateWellKnownSid(type,nullptr,buffer.data(),&size)){error=windowsError("CreateWellKnownSid");return false;}
                launch->capabilitySids.push_back(std::move(buffer));
            }
            for(auto &sid:launch->capabilitySids)launch->capabilities.push_back({sid.data(),SE_GROUP_ENABLED});
        }
        launch->security.AppContainerSid=launch->container;
        launch->security.Capabilities=launch->capabilities.empty()?nullptr:launch->capabilities.data();
        launch->security.CapabilityCount=DWORD(launch->capabilities.size());
    }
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

    const DWORD attributeCount=container?2:1;
    SIZE_T size=0;
    InitializeProcThreadAttributeList(nullptr,attributeCount,0,&size);
    launch->attributeBuffer.resize(size);
    auto list=reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(launch->attributeBuffer.data());
    if(!InitializeProcThreadAttributeList(list,attributeCount,0,&size)){error=windowsError("InitializeProcThreadAttributeList");return false;}
    launch->attributes=list;
    if(!UpdateProcThreadAttribute(list,0,PROC_THREAD_ATTRIBUTE_JOB_LIST,&launch->job,sizeof(HANDLE),nullptr,nullptr)){
        error=windowsError("UpdateProcThreadAttribute");return false;
    }
    if(container && !UpdateProcThreadAttribute(list,0,PROC_THREAD_ATTRIBUTE_SECURITY_CAPABILITIES,&launch->security,
                                               sizeof(launch->security),nullptr,nullptr)){
        error=windowsError("UpdateProcThreadAttribute (AppContainer)");return false;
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
        const bool confined=handle && IsProcessInJob(handle,launch->job,&inside) && inside &&
                            (!launch->container || runsInAppContainer(handle));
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
