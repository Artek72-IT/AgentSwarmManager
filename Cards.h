#pragma once
#include <QJsonObject>
#include <QStringList>
#include <functional>

// Project cards: one card for each subject (a product, a customer, a machine, a file), with everything known about it.
// The store is Schede/schede.json. A link between two cards is stored once and shown on both. Every fact an agent writes
// rests on a passage that the Manager finds verbatim in a project file. Rules without files or interface: ProjectCards.cpp
// reads and writes them.
namespace Cards{

// Reads a project file by its path; false when it cannot be read.
using Reader=std::function<bool(const QString &path,QString &text)>;

inline constexpr int maxCards=500,maxFacts=60,maxText=320,minQuote=8,maxQuote=320,maxLinks=16,maxData=4,maxAliases=8;

// The title of the card with this title or alias (letter case ignored); empty if there is none.
QString find(const QJsonObject &store,const QString &name);
// Checks one card of a write_card request and puts it in the store. Returns the problems: with any, the store is unchanged.
// notes: what was saved differently from the request, or still waits for another card.
QStringList save(QJsonObject &store,const QJsonObject &request,const QString &today,const Reader &read,QStringList *notes=nullptr);
// The card as Markdown, with its links, the current content of its data files and its sources. With quotes, for the user,
// it also shows the passage under every fact worded by the agent.
QString render(const QJsonObject &store,const QString &title,const Reader &read,bool quotes=false);
// The cards linked to a card, highest weight first.
QStringList linked(const QJsonObject &store,const QString &title);
// Titles, aliases and number of links, one card a line.
QString listing(const QJsonObject &store);
// The cards named in a text, the ones named first in it first.
QStringList mentioned(const QJsonObject &store,const QString &text);
// The name of the card's Markdown file, without folder.
QString fileName(const QString &title);
// The part of a Markdown text under a heading, up to the next heading of the same or higher level; the whole text without one.
QString section(const QString &markdown,const QString &heading);

}
