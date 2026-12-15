// Checks where the agents' C++ tools find the compiler and the Qt SDK (Toolchain.cpp): the environment first, then the
// folders a release package carries beside the executable, then the build's own compiler and Qt.
// Usage: ToolchainTest.exe   (prints one line per failed check and the count of passed checks)
#include "../../Toolchain.h"
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <cstdio>

namespace{
int passed=0, failed=0;
void expect(bool ok,const QString &what){
    if(ok){++passed;return;}
    ++failed;
    std::printf("FAIL  %s\n",qPrintable(what));
}
void touch(const QString &path){
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    file.open(QIODevice::WriteOnly);
}
}

int main(){
    QTemporaryDir root;
    const QString app=root.filePath("app"),custom=root.filePath("custom");
    QDir().mkpath(app);
    qputenv("ASM_MINGW_BIN","");
    qputenv("ASM_QT_SDK","");
    const QString fallback=Toolchain::compilerBin(app);   // the build's own compiler, if this machine has it

    touch(app+"/mingw64/bin/g++.exe");
    touch(app+"/sdk/include/QtCore/QtCore");
    expect(Toolchain::qtSdk(app).isEmpty() || Toolchain::qtSdk(app)!=QDir::cleanPath(app+"/sdk"),
           "an sdk folder without the import library is not used");
    touch(app+"/sdk/lib/libQt6Core.a");
    expect(Toolchain::compilerBin(app)==QDir::cleanPath(app+"/mingw64/bin"),"the packaged compiler wins over the build's");
    expect(Toolchain::qtSdk(app)==QDir::cleanPath(app+"/sdk"),"the packaged sdk wins over the build's");

    touch(custom+"/bin/g++.exe");
    qputenv("ASM_MINGW_BIN",QFile::encodeName(custom+"/bin"));
    expect(Toolchain::compilerBin(app)==QDir::cleanPath(custom+"/bin"),"ASM_MINGW_BIN wins");
    qputenv("ASM_MINGW_BIN",QFile::encodeName(root.filePath("missing")));
    expect(Toolchain::compilerBin(app)==QDir::cleanPath(app+"/mingw64/bin"),"a missing ASM_MINGW_BIN folder is skipped");
    qputenv("ASM_MINGW_BIN","");

    QFile::remove(app+"/mingw64/bin/g++.exe");
    expect(Toolchain::compilerBin(app)==fallback,"without a packaged compiler the build's compiler (or none) is used");
    expect(Toolchain::unavailableMessage().contains("Python"),"the refusal points to Python tools");
    std::printf("%d/%d checks passed\n",passed,passed+failed);
    return failed?1:0;
}
