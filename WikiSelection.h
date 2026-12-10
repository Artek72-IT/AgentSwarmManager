#pragma once

#include <QJsonArray>
#include <QJsonObject>

// Only rank a complete, small result set. A partial page could hide the best note.
inline QJsonObject wikiNoteChoices(const QJsonObject &page){
    const auto matches=page.value("matches").toArray();
    if(!page.value("next_offset").isNull() || matches.isEmpty() || matches.size()>4)return {};
    QJsonObject choices;
    for(const auto &value:matches){
        const auto hit=value.toObject();
        if(hit.value("path").toString().isEmpty())return {};
        choices.insert(QString("note_%1").arg(choices.size()+1),hit);
    }
    return choices;
}
