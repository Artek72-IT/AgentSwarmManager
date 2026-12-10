#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <functional>

namespace ExperimentChecks {
QString validate(const QJsonValue &checks);
bool validArtifactName(const QString &name);
QJsonObject evaluate(const QJsonArray &checks,const QString &summary,
                     const std::function<bool(const QString &,QByteArray &,QString &)> &readArtifact);
}
