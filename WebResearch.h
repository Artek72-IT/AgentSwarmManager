#pragma once
// Web research for AgentWiki: search requests and results, the address check before a download, and the plain text of a
// downloaded page. No network here: ProjectPanel sends the requests (WikiResearch.cpp).
#include <QByteArray>
#include <QHostAddress>
#include <QJsonArray>
#include <QNetworkRequest>
#include <QString>
#include <QUrl>

namespace WebResearch{

// The search services AgentWiki can use. The key is the user's, saved with credentials() or read from the environment.
inline const QString tavily=QStringLiteral("Tavily");
inline const QString brave=QStringLiteral("Brave Search");
QStringList services();
QString keyVariable(const QString &service);         // TAVILY_API_KEY, BRAVE_SEARCH_API_KEY
QString portal(const QString &service);              // where the user creates the key

struct SearchRequest{
    QNetworkRequest request;
    QByteArray body;      // empty: GET
    QString error;        // set when the query cannot be sent
};
// recencyDays: 0 = any date; otherwise only results from about that many days (day, week, month or year for the service).
// baseUrl replaces the service's address (tests).
SearchRequest searchRequest(const QString &service,const QString &key,const QString &query,int recencyDays,int count,
                            const QString &baseUrl={});
// The results of a search response: [{title,url,snippet,date}], at most `count`.
QJsonArray searchResults(const QString &service,const QByteArray &response,int count,QString &error);

// A URL AgentWiki may ask the Manager to download: http or https, a host name or address, no user name or password.
bool acceptableUrl(const QUrl &url,QString &error);
// An address the Manager may connect to for AgentWiki: not this computer, not the local network, not link-local,
// multicast or reserved ranges. The check runs on every address the host name resolves to, and again after redirects.
bool publicAddress(const QHostAddress &address);

// Readable text of a downloaded document. HTML loses scripts, styles and markup and keeps paragraphs, headings, list
// items and table rows on their own lines; entities are decoded. Plain text, CSV and JSON are returned as they are.
QString pageText(const QByteArray &bytes,const QString &contentType);
// The title of an HTML page, or an empty string.
QString pageTitle(const QByteArray &bytes);
// Content types the Manager downloads for AgentWiki.
bool textContent(const QString &contentType);

// File name for a downloaded page in Wiki/Web: host, a short slug of the path and 8 characters of the URL hash.
QString sourceFileName(const QUrl &url);
// File name for a topic note in Wiki/Argomenti: the title with unsafe characters replaced, or empty if none remains.
QString topicFileName(const QString &title);

}
