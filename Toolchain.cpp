#include "Toolchain.h"
#include <QDir>
#include <QFileInfo>
#include <QStringList>

#ifndef ASM_BUILD_CXX_BIN
#define ASM_BUILD_CXX_BIN ""
#endif
#ifndef ASM_QT_SDK
#define ASM_QT_SDK ""
#endif

namespace Toolchain{

namespace{

QString firstMatch(const QStringList &candidates,const QStringList &required){
    for(const auto &candidate:candidates){
        if(candidate.trimmed().isEmpty())continue;
        const QDir folder(candidate);
        bool complete=folder.exists();
        for(const auto &file:required)complete=complete && QFileInfo(folder.filePath(file)).isFile();
        if(complete)return QDir::cleanPath(folder.absolutePath());
    }
    return {};
}

}

QString compilerBin(const QString &applicationDir){
    return firstMatch({qEnvironmentVariable("ASM_MINGW_BIN"),QDir(applicationDir).filePath("mingw64/bin"),
                       QString::fromUtf8(ASM_BUILD_CXX_BIN)},{"g++.exe"});
}

QString qtSdk(const QString &applicationDir){
    return firstMatch({qEnvironmentVariable("ASM_QT_SDK"),QDir(applicationDir).filePath("sdk"),QString::fromUtf8(ASM_QT_SDK)},
                      {"include/QtCore/QtCore","lib/libQt6Core.a"});
}

QString unavailableMessage(){
    return "C++ tools are not available on this installation: no MinGW 13.1 compiler was found. Write the tool in "
           "Python instead. (To enable C++ tools, use the full release package or set ASM_MINGW_BIN to the bin folder "
           "of MinGW 13.1.)";
}

}
