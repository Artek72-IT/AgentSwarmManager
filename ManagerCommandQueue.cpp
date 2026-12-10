#include "ManagerCommandQueue.h"
#include <windows.h>
#include <aclapi.h>
#include <sddl.h>
#include <array>

namespace {
constexpr qint64 maxRequestBytes=65536;
constexpr std::array<const char *,3> folderNames{"Inbox","Processing","Outbox"};
using Handle=std::unique_ptr<void,decltype(&CloseHandle)>;
using LocalMemory=std::unique_ptr<void,decltype(&LocalFree)>;

QString nativePath(const QString &path){return QDir::toNativeSeparators(path);}

QByteArray currentUser(){
    HANDLE rawToken=nullptr;
    if(!OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY,&rawToken))return {};
    Handle token(rawToken,&CloseHandle);
    DWORD size=0;
    GetTokenInformation(token.get(),TokenUser,nullptr,0,&size);
    if(!size)return {};
    QByteArray data(size,Qt::Uninitialized);
    if(!GetTokenInformation(token.get(),TokenUser,data.data(),size,&size))return {};
    return data;
}

bool privateDirectory(HANDLE handle,PSID user){
    PSID owner=nullptr;
    PACL acl=nullptr;
    PSECURITY_DESCRIPTOR raw=nullptr;
    const DWORD result=GetSecurityInfo(handle,SE_FILE_OBJECT,OWNER_SECURITY_INFORMATION|DACL_SECURITY_INFORMATION,
        &owner,nullptr,&acl,nullptr,&raw);
    LocalMemory descriptor(raw,&LocalFree);
    if(result!=ERROR_SUCCESS || !owner || !EqualSid(owner,user) || !acl)return false;
    SECURITY_DESCRIPTOR_CONTROL control{};
    DWORD revision=0;
    if(!GetSecurityDescriptorControl(raw,&control,&revision) || !(control&SE_DACL_PROTECTED))return false;
    bool userAccess=false;
    for(DWORD i=0;i<acl->AceCount;++i){
        void *item=nullptr;
        if(!GetAce(acl,i,&item))return false;
        const auto *header=static_cast<ACE_HEADER *>(item);
        if(header->AceType!=ACCESS_ALLOWED_ACE_TYPE)return false;
        const auto *ace=static_cast<ACCESS_ALLOWED_ACE *>(item);
        auto sid=const_cast<DWORD *>(&ace->SidStart);
        if(EqualSid(sid,user))userAccess|=(header->AceFlags&INHERIT_ONLY_ACE)==0;
        else if(!IsWellKnownSid(sid,WinLocalSystemSid))return false;
    }
    return userAccess;
}

Handle openDirectory(const QString &path,PSID user,SECURITY_ATTRIBUTES &security){
    const auto native=nativePath(path).toStdWString();
    if(!CreateDirectoryW(native.c_str(),&security) && GetLastError()!=ERROR_ALREADY_EXISTS)return {nullptr,&CloseHandle};
    // Keep the directory open without delete sharing so its name cannot be replaced while polling.
    const HANDLE raw=CreateFileW(native.c_str(),READ_CONTROL|FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE,
        nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
    if(raw==INVALID_HANDLE_VALUE)return {nullptr,&CloseHandle};
    Handle handle(raw,&CloseHandle);
    BY_HANDLE_FILE_INFORMATION info{};
    if(!GetFileInformationByHandle(raw,&info) || !(info.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY) ||
       (info.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT) || !privateDirectory(raw,user))return {nullptr,&CloseHandle};
    return handle;
}

QString nextFile(const QDir &directory){
    const auto files=directory.entryList({"*.json"},QDir::Files|QDir::System,QDir::Time|QDir::Reversed);
    for(const auto &file:files){
        const auto id=file.chopped(5);
        const QUuid uuid(id);
        if(file.endsWith(".json") && !uuid.isNull() && uuid.toString(QUuid::WithoutBraces)==id)return file;
    }
    return {};
}

QByteArray readCommand(const QString &path){
    const auto native=nativePath(path).toStdWString();
    const HANDLE raw=CreateFileW(native.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
    if(raw==INVALID_HANDLE_VALUE)return {};
    Handle handle(raw,&CloseHandle);
    BY_HANDLE_FILE_INFORMATION info{};
    if(!GetFileInformationByHandle(raw,&info) || GetFileType(raw)!=FILE_TYPE_DISK || info.nNumberOfLinks!=1 ||
       (info.dwFileAttributes&(FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_DIRECTORY)) ||
       info.nFileSizeHigh || info.nFileSizeLow>maxRequestBytes)return {};
    QByteArray bytes(info.nFileSizeLow,Qt::Uninitialized);
    DWORD count=0;
    if(!ReadFile(raw,bytes.data(),info.nFileSizeLow,&count,nullptr) || count!=info.nFileSizeLow)return {};
    return bytes;
}
}

struct ManagerCommandQueue::DirectoryHandles {
    std::vector<Handle> values;
};

ManagerCommandQueue::ManagerCommandQueue(QString root,Execute execute,ReportError reportError)
    :root(std::move(root)),execute(std::move(execute)),reportError(std::move(reportError)){
    timer.setInterval(500);
    QObject::connect(&timer,&QTimer::timeout,&timer,[this]{poll();});
}

ManagerCommandQueue::~ManagerCommandQueue()=default;

bool ManagerCommandQueue::start(QString &error){
    const auto data=currentUser();
    if(data.isEmpty()){error="Could not determine the Windows account for the command queue.";return false;}
    auto user=reinterpret_cast<const TOKEN_USER *>(data.constData())->User.Sid;
    LPWSTR sid=nullptr;
    if(!ConvertSidToStringSidW(user,&sid)){error="Could not resolve the command queue owner.";return false;}
    LocalMemory sidMemory(sid,&LocalFree);
    const QString owner=QString::fromWCharArray(sid);
    const auto sddl=("O:"+owner+"D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;"+owner+")").toStdWString();
    PSECURITY_DESCRIPTOR raw=nullptr;
    if(!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(),SDDL_REVISION_1,&raw,nullptr)){
        error="Could not build the command queue permissions.";return false;
    }
    LocalMemory descriptor(raw,&LocalFree);
    SECURITY_ATTRIBUTES security{sizeof(SECURITY_ATTRIBUTES),raw,FALSE};
    auto handles=std::make_unique<DirectoryHandles>();
    for(const auto &path:QStringList{root,QDir(root).filePath(folderNames[0]),QDir(root).filePath(folderNames[1]),
                                    QDir(root).filePath(folderNames[2])}){
        auto handle=openDirectory(path,user,security);
        if(!handle){error="Could not open a private command queue directory: "+nativePath(path);return false;}
        handles->values.push_back(std::move(handle));
    }
    auto consumer=std::make_unique<QLockFile>(QDir(root).filePath("Manager.lock"));
    consumer->setStaleLockTime(0);
    if(!consumer->tryLock()){error="The command queue is locked or cannot be written.";return false;}
    directories=std::move(handles);
    lock=std::move(consumer);
    timer.start();
    return true;
}

void ManagerCommandQueue::poll(){
    if(polling)return;
    QScopedValueRollback guard(polling,true);
    const QDir queue(root);
    const QDir inbox(queue.filePath(folderNames[0])),processing(queue.filePath(folderNames[1])),outbox(queue.filePath(folderNames[2]));
    QString name=pendingName.isEmpty()?nextFile(processing):pendingName;
    if(name.isEmpty()){
        name=nextFile(inbox);
        if(name.isEmpty())return;
        const auto from=nativePath(inbox.filePath(name)).toStdWString();
        const auto to=nativePath(processing.filePath(name)).toStdWString();
        if(!MoveFileExW(from.c_str(),to.c_str(),0)){reportError("Could not claim "+name);return;}
    }
    const auto claimed=processing.filePath(name);
    const auto receipt=outbox.filePath(name);
    if(QFileInfo::exists(receipt)){
        if(!QFile::remove(claimed))reportError("Could not remove the processed command "+name);
        pendingName.clear();
        pendingReceipt.clear();
        return;
    }
    if(pendingName.isEmpty()){
        const auto id=name.chopped(5);
        const auto request=QJsonDocument::fromJson(readCommand(claimed));
        auto result=request.isObject()?execute(id,request.object()):
            QJsonObject{{"status",400},{"error","Submit one UTF-8 JSON object, at most 65536 bytes."}};
        result["command_id"]=id;
        pendingName=name;
        pendingReceipt=QJsonDocument(result).toJson(QJsonDocument::Indented);
    }
    QSaveFile output(receipt);
    if(!output.open(QIODevice::WriteOnly) || output.write(pendingReceipt)!=pendingReceipt.size() || !output.commit()){
        reportError("Could not save the command receipt "+name);return;
    }
    if(!QFile::remove(claimed))reportError("Could not remove the processed command "+name);
    pendingName.clear();
    pendingReceipt.clear();
}
