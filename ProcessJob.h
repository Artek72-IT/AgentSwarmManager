#pragma once
#include <QString>
#include <QStringList>

class QProcess;

// Limits for a process started on behalf of an agent. They apply to the whole job: the process and everything it starts.
struct ProcessJobLimits{
    qint64 memoryBytes=0;     // committed memory of all processes together; 0 = no limit
    qint64 cpuSeconds=0;      // user-mode CPU time of all processes together; 0 = no limit
    int activeProcesses=0;    // processes alive at the same time; 0 = no limit
};

namespace ProcessJobPresets{
// An approved tool: the venv launcher and Python, or the compiled executable.
inline constexpr ProcessJobLimits tool{2LL*1024*1024*1024,120,4};
// g++ with its sub-processes (cc1plus, as, collect2, ld).
inline constexpr ProcessJobLimits compiler{4LL*1024*1024*1024,300,8};
// Python venv creation, pip install from the approved wheel folder, package version check.
inline constexpr ProcessJobLimits pythonSetup{2LL*1024*1024*1024,300,16};
}

// A Windows AppContainer around the process, on top of the job: the process sees only the folders listed here (and
// what Windows opens to every app container, such as System32), cannot reach other processes' objects and, without
// `network`, has no network at all. With `network` it may connect to the internet and the local network, never to this
// computer's loopback services (the Manager API included).
// Access is granted to the container's identity (profile AgentSwarmManager.PrivateTools) in each folder's permissions,
// inherited by what the folder holds, once: a folder that already grants it is not changed again.
struct AppContainerAccess{
    QStringList readable;     // folders (or single files) the process may read and execute
    QStringList writable;     // folders the process may also create, change and delete files in
    bool network=false;       // outbound internet and local network (internetClient, privateNetworkClientServer)
};

// Prepares `process` so that QProcess::start() creates it inside a new Windows Job Object. Call it before start().
// - The process is placed in the job at creation (PROC_THREAD_ATTRIBUTE_JOB_LIST): no child can start outside it,
//   and breaking away from the job is not allowed.
// - When the main process ends, or the QProcess is destroyed, or the Manager exits, every process left in the job is
//   terminated, so a tool cannot leave background processes behind.
// - The job applies `limits`, forbids access to the desktop, the clipboard, global atoms, other processes' windows and
//   system settings, and ends a process on an unhandled exception instead of showing an error dialog.
// - After start, the Manager checks that the process is really in the job and kills it otherwise.
// - With `container`, the process is created inside that AppContainer as well; after start the Manager checks it and
//   kills a process that is not.
// Returns false, with a reason, if the job or the container cannot be prepared: the caller must not start the process.
bool confineToJob(QProcess *process,const ProcessJobLimits &limits,QString &error,
                  const AppContainerAccess *container=nullptr);

// Explains an exit code caused by a job limit, or returns an empty string.
QString processJobExitNote(int exitCode);
