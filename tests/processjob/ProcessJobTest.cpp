// Checks the Windows Job Object that confines processes started for agents (ProcessJob.cpp).
// Usage: ProcessJobTest.exe [path\to\python.exe]   (default: ASM_PYTHON, then python.exe on PATH)
// Each case runs a small Python script under confineToJob() and checks what the job allowed.
#include "../../ProcessJob.h"
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QProcess>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTemporaryDir>
#include <cstdio>
#include <functional>
#include <windows.h>

namespace{
struct Outcome{
    bool started=false;
    int exitCode=-1;
    QProcess::ExitStatus status=QProcess::NormalExit;
    QString out,err;
    qint64 elapsedMs=0;
};

Outcome runConfined(const QString &python,const QString &script,const ProcessJobLimits &limits,
                    const AppContainerAccess *container=nullptr){
    Outcome result;
    QProcess process;
    QString error;
    if(!confineToJob(&process,limits,error,container)){
        result.err="confineToJob: "+error;
        return result;
    }
    QElapsedTimer clock;
    clock.start();
    process.start(python,{"-I","-c",script});
    result.started=process.waitForStarted(10000);
    if(result.started && !process.waitForFinished(60000))process.kill();
    process.waitForFinished(5000);
    result.elapsedMs=clock.elapsed();
    result.exitCode=process.exitCode();
    result.status=process.exitStatus();
    result.out=QString::fromUtf8(process.readAllStandardOutput()).trimmed();
    result.err=QString::fromUtf8(process.readAllStandardError()).trimmed();
    return result;
}

bool processAlive(DWORD pid){
    HANDLE handle=OpenProcess(SYNCHRONIZE,FALSE,pid);
    if(!handle)return false;
    const bool alive=WaitForSingleObject(handle,3000)==WAIT_TIMEOUT;
    CloseHandle(handle);
    return alive;
}
}

int main(int argc,char **argv){
    QCoreApplication app(argc,argv);
    // Same lookup as ProjectPanel::pythonExecutable(): the WindowsApps python.exe is only a Store alias.
    QString python=argc>1?QString::fromLocal8Bit(argv[1]):qEnvironmentVariable("ASM_PYTHON");
    if(python.isEmpty()){
        const QDir installations(QDir::homePath()+"/AppData/Local/Python");
        for(const auto &directory:installations.entryList({"pythoncore-3.*-64"},QDir::Dirs,QDir::Name|QDir::Reversed)){
            if(QFileInfo(installations.filePath(directory+"/python.exe")).isFile()){
                python=installations.filePath(directory+"/python.exe");
                break;
            }
        }
    }
    if(python.isEmpty())python=QStandardPaths::findExecutable("python.exe");
    if(python.isEmpty()){std::fprintf(stderr,"python.exe not found; pass its path as the first argument\n");return 2;}
    std::printf("Python: %s\n\n",qPrintable(python));

    const ProcessJobLimits normal{512LL*1024*1024,30,4};
    int failures=0;
    auto check=[&failures](const char *name,bool passed,const Outcome &o,const QString &detail={}){
        std::printf("%s  %s\n",passed?"PASS":"FAIL",name);
        if(!passed){
            ++failures;
            std::printf("      exit %d, status %d, %lld ms\n      stdout: %s\n      stderr: %s\n",o.exitCode,int(o.status),
                        o.elapsedMs,qPrintable(o.out.left(400)),qPrintable(o.err.right(400)));
        }
        if(!detail.isEmpty())std::printf("      %s\n",qPrintable(detail));
    };

    {
        // Read the limits of the innermost job from inside the process: this tells our job apart from any job the
        // test itself may already run in (for example a terminal or IDE job).
        const auto o=runConfined(python,
            "import ctypes\nfrom ctypes import wintypes\n"
            "class B(ctypes.Structure):\n    _fields_=[('a',ctypes.c_longlong),('b',ctypes.c_longlong),('flags',wintypes.DWORD),"
            "('mn',ctypes.c_size_t),('mx',ctypes.c_size_t),('active',wintypes.DWORD),('aff',ctypes.c_size_t),('pc',wintypes.DWORD),('sc',wintypes.DWORD)]\n"
            "class E(ctypes.Structure):\n    _fields_=[('b',B),('io',ctypes.c_ulonglong*6),('pm',ctypes.c_size_t),('jm',ctypes.c_size_t),('pp',ctypes.c_size_t),('pj',ctypes.c_size_t)]\n"
            "k=ctypes.windll.kernel32\nk.QueryInformationJobObject.argtypes=[ctypes.c_void_p,ctypes.c_int,ctypes.c_void_p,wintypes.DWORD,ctypes.c_void_p]\n"
            "e=E()\nok=k.QueryInformationJobObject(None,9,ctypes.byref(e),ctypes.sizeof(e),None)\n"
            "print(f'{ok} {e.b.active} {e.jm//(1024*1024)}')",normal);
        check("the process runs inside the Manager's job (4 processes, 512 MiB)",o.started && o.exitCode==0 && o.out=="1 4 512",o,o.out);
    }
    {
        const auto o=runConfined(python,
            "import subprocess,sys\np=subprocess.Popen([sys.executable,'-I','-c','import time;time.sleep(60)'])\nprint(p.pid)",normal);
        const DWORD child=o.out.toULong();
        const bool alive=child && processAlive(child);
        check("a child left running is terminated when the tool ends",o.started && o.exitCode==0 && child && !alive,o,
              QString("child pid %1: %2").arg(child).arg(alive?"still running":"terminated"));
    }
    {
        const auto o=runConfined(python,
            "import subprocess,sys\ntry:\n    subprocess.Popen([sys.executable,'-c','pass'],creationflags=0x01000000).wait()\n    print('escaped')\n"
            "except OSError as e:\n    print('refused',e.winerror)",normal);
        check("breaking away from the job is refused",o.started && o.out.startsWith("refused"),o,o.out);
    }
    {
        const auto o=runConfined(python,
            "try:\n    b=bytearray(1024*1024*1024)\n    print('allocated')\nexcept MemoryError:\n    print('memory error')",normal);
        check("memory above the limit is refused (1 GiB with a 512 MiB limit)",o.started && o.out=="memory error",o,o.out);
    }
    {
        const auto o=runConfined(python,"while True: pass",ProcessJobLimits{512LL*1024*1024,2,4});
        const QString note=processJobExitNote(o.exitCode);
        check("CPU time above the limit ends the process (2 s limit)",o.started && !note.isEmpty() && o.elapsedMs<20000,o,
              QString("stopped after %1 ms: %2").arg(o.elapsedMs).arg(note));
    }
    {
        const auto o=runConfined(python,
            "import subprocess,sys\ntry:\n    subprocess.run([sys.executable,'-c','pass'])\n    print('started')\nexcept OSError as e:\n    print('refused',e.winerror)",
            ProcessJobLimits{512LL*1024*1024,30,1});
        check("the process count limit is enforced (limit 1)",o.started && o.out.startsWith("refused"),o,o.out);
    }
    {
        const auto o=runConfined(python,
            "import ctypes\nu=ctypes.windll.user32\nok=u.OpenClipboard(None)\nh=u.GetClipboardData(13) if ok else 0\nif ok: u.CloseClipboard()\nprint('read' if h else 'blocked')",normal);
        check("the clipboard cannot be read",o.started && o.out=="blocked",o,o.out);
    }

    // The AppContainer of private tools: only the granted folders, no loopback, no network unless asked.
    {
        QTemporaryDir granted,hidden;
        QFile secret(hidden.filePath("secret.txt"));
        secret.open(QIODevice::WriteOnly);secret.write("secret");secret.close();
        AppContainerAccess access;
        access.readable={QFileInfo(python).absolutePath()};
        access.writable={granted.path()};
        const QString grantedDir=QDir::toNativeSeparators(granted.path()).replace("\\","\\\\");
        const QString hiddenDir=QDir::toNativeSeparators(hidden.path()).replace("\\","\\\\");
        auto attempt=[&](const QString &action){
            return "try:\n"+action+"\n    print('allowed')\nexcept OSError as e:\n    print('denied',type(e).__name__)";
        };
        auto o=runConfined(python,attempt("    open(r'"+grantedDir+"\\out.txt','w').write('ok')"),normal,&access);
        check("the container writes in a granted folder",o.started && o.out=="allowed",o,o.out);
        o=runConfined(python,attempt("    open(r'"+hiddenDir+"\\secret.txt').read()"),normal,&access);
        check("the container cannot read a folder it was not given",o.started && o.out.startsWith("denied"),o,o.out);
        o=runConfined(python,attempt("    open(r'"+hiddenDir+"\\new.txt','w').write('x')"),normal,&access);
        check("the container cannot write a folder it was not given",o.started && o.out.startsWith("denied"),o,o.out);
        o=runConfined(python,attempt("    import os; os.listdir(os.path.expanduser('~'))"),normal,&access);
        check("the container cannot list the user's profile",o.started && o.out.startsWith("denied"),o,o.out);
        QTcpServer server;
        server.listen(QHostAddress::LocalHost);
        const QString loopback=attempt(QString("    import socket; socket.create_connection(('127.0.0.1',%1),timeout=3).close()").arg(server.serverPort()));
        o=runConfined(python,loopback,normal);
        check("outside the container, the loopback test server is reachable",o.started && o.out=="allowed",o,o.out);
        access.network=true;
        o=runConfined(python,loopback,normal,&access);
        check("the container cannot reach loopback services, even with network",o.started && o.out.startsWith("denied"),o,o.out);
        access.network=false;
        o=runConfined(python,attempt("    import socket; socket.create_connection(('1.1.1.1',443),timeout=3).close()"),normal,&access);
        check("without network, the container cannot connect out",o.started && o.out.startsWith("denied"),o,o.out);
        // DPAPI: data the Windows user encrypted (a private tool's saved keys) must still decrypt inside the container.
        const QString dpapi="import ctypes,sys\nfrom ctypes import wintypes\nclass B(ctypes.Structure):\n    _fields_=[('n',wintypes.DWORD),('p',ctypes.POINTER(ctypes.c_char))]\n"
            "def run(data,protect):\n    i=B(len(data),ctypes.cast(ctypes.create_string_buffer(data,len(data)),ctypes.POINTER(ctypes.c_char)));o=B()\n"
            "    f=ctypes.windll.crypt32.CryptProtectData if protect else ctypes.windll.crypt32.CryptUnprotectData\n"
            "    if not f(ctypes.byref(i),None,None,None,None,0,ctypes.byref(o)):raise OSError(ctypes.GetLastError(),'dpapi')\n"
            "    r=ctypes.string_at(o.p,o.n);ctypes.windll.kernel32.LocalFree(o.p);return r\n";
        o=runConfined(python,dpapi+"print(run(b'segreto',True).hex())",normal);
        const QString blob=o.out;
        o=runConfined(python,dpapi+"try:\n    print(run(bytes.fromhex('"+blob+"'),False).decode())\nexcept OSError as e:\n    print('denied',e.args[0])",normal,&access);
        check("the container decrypts data the user encrypted with DPAPI",o.started && o.out=="segreto",o,o.out);
    }

    std::printf("\n%s\n",failures?"Some checks failed.":"All checks passed.");
    return failures?1:0;
}
