#pragma once
// Helpers shared by the task tool files (ApiTasks, ProjectDocuments, TaskFiles, ToolPublishing, LocalTool).
#include "ProjectPanel.h"
#include "ReadTools.h"
#include "TestHooks.h"
#include "AgentContents.h"
#include "ExperimentChecks.h"
#include "ToolIndex.h"
#include "ProcessJob.h"
#include "Toolchain.h"
#include <QPdfWriter>
#include <QTextDocument>
#include <QTextDocumentFragment>
#include <QTextDocumentWriter>
#include <QtCore/private/qzipreader_p.h>
#include <QtCore/private/qzipwriter_p.h>
#include <windows.h>
#include <optional>

namespace TaskToolsShared {
using ExperimentChecks::validArtifactName;
inline bool artifactBytes(const QString &path,QByteArray &bytes);
inline bool saveArtifact(const QString &path,const QByteArray &bytes);
inline QString sha256(const QByteArray &bytes){
    return QString::fromLatin1(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex());
}
constexpr int limit=65536;
constexpr DWORD progressLimit=16*1024*1024;
const QString progressHeader="# Avanzamento del progetto\n\n## Stato attuale\n\n";
const QString progressHistoryHeader="\n\n## Aggiornamenti\n";
const QString documentConfigName="FORMATI_PROGETTO.json";
const QString agentToolConfigName="TOOL_AGENTI.json";
inline bool generatedDocument(const QString &extension){
    return extension=="pdf" || extension=="docx" || extension=="odt";
}
// The Master tends to reread the progress file to "update" it: point it at record_progress instead.
inline QString progressHint(const QString &name){
    if(QFileInfo(QString(name).replace('\\','/')).fileName().compare("AVANZAMENTO.md",Qt::CaseInsensitive)!=0)return {};
    return " This is the project progress, kept by the Manager. To update it, call record_progress once; "
           "do not read this file again.";
}

inline bool safeDirectory(const QString &path){
    auto attr=GetFileAttributesW(reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(path).utf16()));
    return attr!=INVALID_FILE_ATTRIBUTES && (attr&FILE_ATTRIBUTE_DIRECTORY) && !(attr&FILE_ATTRIBUTE_REPARSE_POINT);
}
inline bool validText(const QByteArray &data){
    QStringDecoder decoder(QStringDecoder::Utf8,QStringConverter::Flag::Stateless);
    QString value=decoder.decode(data);
    return !decoder.hasError() && !value.contains(QChar::Null);
}

inline QString progressRevision(const QString &state){
    return QString::fromLatin1(QCryptographicHash::hash(state.toUtf8(),QCryptographicHash::Sha256).toHex());
}

inline QString progressQuote(QString text){
    text.replace('\n',"\n> ");
    return "> "+text;
}

inline bool progressText(const QString &text){
    return std::all_of(text.constBegin(),text.constEnd(),[](QChar ch){
        return ch.category()!=QChar::Other_Control || ch=='\n' || ch=='\t';
    });
}

inline bool renderDocument(const QString &extension, const QString &text, QByteArray &bytes){
    QBuffer buffer;
    if(!buffer.open(QIODevice::WriteOnly))return false;
    if(extension=="docx"){
        const QString ns="http://schemas.openxmlformats.org/wordprocessingml/2006/main";
        QByteArray document;
        QXmlStreamWriter xml(&document);
        xml.writeStartDocument();
        xml.writeStartElement(ns,"document");
        xml.writeDefaultNamespace(ns);
        xml.writeStartElement(ns,"body");
        QString normalized=text;
        normalized.replace("\r\n","\n").replace('\r','\n');
        for(const auto &line:normalized.split('\n')){
            xml.writeStartElement(ns,"p");
            xml.writeStartElement(ns,"r");
            xml.writeStartElement(ns,"t");
            xml.writeAttribute("xml:space","preserve");
            xml.writeCharacters(line);
            xml.writeEndElement();
            xml.writeEndElement();
            xml.writeEndElement();
        }
        xml.writeEndDocument();
        if(xml.hasError())return false;

        QZipWriter zip(&buffer);
        zip.addFile("[Content_Types].xml",
            "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
            "<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>"
            "<Override PartName=\"/word/document.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.wordprocessingml.document.main+xml\"/>"
            "</Types>");
        zip.addFile("_rels/.rels",
            "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
            "<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument\" Target=\"word/document.xml\"/>"
            "</Relationships>");
        zip.addFile("word/document.xml",document);
        zip.close();
        if(zip.status()!=QZipWriter::NoError)return false;
    }else{
        QTextDocument document;
        document.setPlainText(text);
        if(extension=="pdf"){
            QPdfWriter writer(&buffer);
            document.print(&writer);
        }else{
            QTextDocumentWriter writer(&buffer,"odf");
            if(!writer.write(&document))return false;
        }
    }
    bytes=buffer.data();
    return !bytes.isEmpty() && (extension!="pdf" || (bytes.startsWith("%PDF-") && bytes.trimmed().endsWith("%%EOF")));
}


inline bool artifactDirectory(const QString &path){
    return (QDir(path).exists() || QDir().mkpath(path)) && safeDirectory(path);
}

inline bool artifactBytes(const QString &path,QByteArray &bytes){
    auto handle=CreateFileW(reinterpret_cast<LPCWSTR>(path.utf16()),GENERIC_READ,FILE_SHARE_READ,
                            nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
    if(handle==INVALID_HANDLE_VALUE)return false;
    std::unique_ptr<void,decltype(&CloseHandle)> guard(handle,CloseHandle);
    BY_HANDLE_FILE_INFORMATION info{};
    if(!GetFileInformationByHandle(handle,&info) || GetFileType(handle)!=FILE_TYPE_DISK || info.nNumberOfLinks!=1 ||
       (info.dwFileAttributes&(FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_DIRECTORY)) ||
       info.nFileSizeHigh || info.nFileSizeLow>128*1024*1024)return false;
    DWORD count=0;
    bytes.resize(info.nFileSizeLow);
    return ReadFile(handle,bytes.data(),bytes.size(),&count,nullptr) && count==info.nFileSizeLow;
}

inline bool saveArtifact(const QString &path,const QByteArray &bytes){
    QSaveFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes)==bytes.size() && file.commit();
}

inline QString numberedArtifact(const QString &name,int version){
    QFileInfo info(name);
    return info.completeBaseName()+"_"+QString::number(version)+"."+info.suffix();
}

inline bool archiveArtifacts(const QString &task,const QString &guides,const QString &name,
                      const std::optional<QByteArray> &tool,const std::optional<QByteArray> &guide){
    if(!tool && !guide)return true;
    const QString toolArchive=task+"/Revisions",guideArchive=guides+"/Revisions";
    if((tool && !artifactDirectory(toolArchive)) || (guide && !artifactDirectory(guideArchive)))return false;
    for(int version=1;;++version){
        const QString suffix=numberedArtifact(name,version);
        const QString toolPath=toolArchive+"/"+suffix,guidePath=guideArchive+"/"+suffix+".md";
        const bool toolExists=QFileInfo::exists(toolPath),guideExists=QFileInfo::exists(guidePath);
        if(toolExists || guideExists){
            QByteArray existingTool,existingGuide;
            if(toolExists==tool.has_value() && guideExists==guide.has_value() &&
               (!tool || (artifactBytes(toolPath,existingTool) && existingTool==*tool)) &&
               (!guide || (artifactBytes(guidePath,existingGuide) && existingGuide==*guide)))return true;
            continue;
        }
        if(tool && !saveArtifact(toolPath,*tool))return false;
        if(guide && !saveArtifact(guidePath,*guide)){
            if(tool)QFile::remove(toolPath);
            return false;
        }
        return true;
    }
}


}  // namespace TaskToolsShared
