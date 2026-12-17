#pragma once
#include <QString>
#include <QStringList>

// Project files an MCP client may read or write in an MCP experiment (ManagerMcpConfig.cpp). Paths are relative to the
// project folder, with / as separator. Reading: text files under TaskFiles, ProjectDocuments, WebAddons, Flusso and Wiki.
// Writing: documents under ProjectDocuments and the files of a web add-on under WebAddons/<name>/. These rules check
// only the path text; the caller also refuses links and junctions on disk (tests/provider/McpFilesTest.cpp).
namespace McpFiles{

enum class Access{Read,Write};

inline constexpr qint64 maxReadBytes=256*1024;   // a longer file is returned cut, with truncated=true
inline constexpr int maxWriteChars=60000;          // the bridge's JSON body is at most 64 KiB
inline constexpr int maxListed=500;

// Empty when the path may be used for this access; otherwise the reason. normalized receives the path with / separators.
QString check(const QString &path,Access access,QString &normalized);

// Empty when the folder may be listed (a read root or a folder inside one).
QString checkFolder(const QString &folder,QString &normalized);

}
