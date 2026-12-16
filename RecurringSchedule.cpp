#include "RecurringSchedule.h"
#include <QRegularExpression>

namespace Recurring{

QDateTime nextRun(const QDateTime &next,int everyMinutes,const QDateTime &now){
    const qint64 step=qint64(everyMinutes)*60;
    if(step<=0 || next>now)return next.toUTC();
    const qint64 behind=next.secsTo(now);
    return next.addSecs((behind/step+1)*step).toUTC();
}

QString parse(const QJsonObject &input,const QDateTime &now,Schedule &out){
    static const QStringList known{"id","name","markdown","every_minutes","start","enabled","token_budget","project","agent"};
    for(auto it=input.begin();it!=input.end();++it)
        if(!known.contains(it.key()))return "Unknown field: "+it.key()+".";
    static const QRegularExpression idFormat(R"(\A[0-9a-f]{8}-(?:[0-9a-f]{4}-){3}[0-9a-f]{12}\z)");
    out=Schedule{};
    if(input.contains("id")){
        out.id=input.value("id").toString();
        if(!idFormat.match(out.id).hasMatch())return "Invalid id.";
    }
    out.name=input.value("name").toString().simplified();
    if(out.name.isEmpty() || out.name.size()>80)return "Give a name of 1-80 characters.";
    out.markdown=input.value("markdown").toString();
    if(out.markdown.trimmed().isEmpty() || out.markdown.size()>60000 || out.markdown.contains(QChar::Null))
        return "Give the assignment in Markdown (at most 60000 characters).";
    const auto every=input.value("every_minutes");
    if(!every.isDouble() || every.toDouble()!=double(every.toInteger()) ||
       every.toInteger()<minimumMinutes || every.toInteger()>maximumMinutes)
        return QString("every_minutes must be a whole number from %1 to %2.").arg(minimumMinutes).arg(maximumMinutes);
    out.everyMinutes=int(every.toInteger());
    if(input.contains("enabled")){
        if(!input.value("enabled").isBool())return "enabled must be true or false.";
        out.enabled=input.value("enabled").toBool();
    }
    if(input.contains("token_budget")){
        const auto budget=input.value("token_budget");
        if(!budget.isDouble() || budget.toInteger()<0 || budget.toInteger()>10000000)
            return "token_budget must be from 0 (project budget) to 10000000.";
        out.tokenBudget=int(budget.toInteger());
    }
    if(input.contains("agent")){
        out.agent=input.value("agent").toString();
        if(out.agent!="AgentMaster" && out.agent!="AgentWiki")return "agent must be AgentMaster or AgentWiki.";
    }
    QDateTime start=now;
    if(input.contains("start") && !input.value("start").toString().trimmed().isEmpty()){
        start=QDateTime::fromString(input.value("start").toString().trimmed(),Qt::ISODate);
        if(!start.isValid())return "start must be a date and time in ISO 8601, for example 2026-12-15T08:00.";
    }
    if(start>now || start.secsTo(now)<=startGraceSeconds)out.nextUtc=start.toUTC();
    else out.nextUtc=nextRun(start,out.everyMinutes,now);
    return {};
}

QString describe(int everyMinutes){
    if(everyMinutes%(7*24*60)==0)return everyMinutes==7*24*60?QString("every week"):QString("every %1 weeks").arg(everyMinutes/(7*24*60));
    if(everyMinutes%(24*60)==0)return everyMinutes==24*60?QString("every day"):QString("every %1 days").arg(everyMinutes/(24*60));
    if(everyMinutes%60==0)return everyMinutes==60?QString("every hour"):QString("every %1 h").arg(everyMinutes/60);
    return QString("every %1 min").arg(everyMinutes);
}

}
