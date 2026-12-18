#pragma once
#include <QByteArray>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>

// Web add-ons: pages a project adds to the web dashboard, installed by the user in <project>/WebAddons/<name>/ with an
// addon.json ({"title", "entry", "data": [...]}) and the page's own files. The Manager serves the files under
// /addons/<name>/ and the dashboard shows each add-on in its own tab, inside a sandboxed frame that cannot call the API:
// the dashboard reads the files the add-on declares in "data" and passes them to the frame.
// These functions read only the project folder and start nothing (tests/provider/WebAddonsTest.cpp).
namespace WebAddons{

inline constexpr qint64 maxAssetBytes=4*1024*1024;      // one page file
inline constexpr qint64 maxDataFileBytes=1024*1024;     // one data file; larger ones are listed without text
inline constexpr qint64 maxDataBytes=6*1024*1024;       // all the data passed in one read
inline constexpr int maxDataFiles=300;

bool validName(const QString &name);

// The add-ons of the project folder, by name: name, title, entry, data (the declared patterns). Folders without a valid
// addon.json or entry file are skipped.
QJsonArray list(const QString &projectRoot);

// A file of an add-on, by its path inside the add-on folder ("" = the entry). False if missing, outside the folder,
// of a type not served, or too large.
bool asset(const QString &projectRoot,const QString &name,const QString &path,QByteArray &bytes,QByteArray &mime);

// The text files the add-on declares in "data": paths relative to the project folder, with * and ? allowed in the last
// part only. Only .json, .csv, .tsv, .md, .txt and .log files inside the project folder. Returns name and files
// [{path, modified, size, text}] (text missing for a file over maxDataFileBytes) and truncated when the limits cut it.
bool data(const QString &projectRoot,const QString &name,QJsonObject &out,QString &error);

// Actions an add-on declares in addon.json, which the user can start from its page after a confirmation in the dashboard:
//   "actions": {"<id>": {"title": "...", "tool": "<PrivateTools folder>", "input": {fixed fields},
//                        "options": {"<key>": {"type": "choice"|"integer"|"text"|"boolean", ...}}}}
// choice: "values" (strings); integer: "min", "max"; text: "max" (length, at most 200) and optional "pattern" (the
// whole value must match); every option may have "default" and "label". The private tool must accept the command
// (input.command) in its tool.json "long_runs". resolveAction checks the options the page sends against these
// declarations and returns {"action", "title", "tool", "input"}: the fixed fields with the chosen options, the JSON
// object the tool reads on stdin. Unknown actions, unknown options and invalid values are refused.
bool resolveAction(const QString &projectRoot,const QString &name,const QString &action,const QJsonObject &options,
                   QJsonObject &resolved,QString &error);

}
