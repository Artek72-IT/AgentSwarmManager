#include "DecisionProfiles.h"
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>
#include <algorithm>

namespace DecisionProfiles{

namespace{
const QRegularExpression &idPattern(){static const QRegularExpression p(R"(\A[a-z][a-z0-9_]{0,39}\z)");return p;}
const QRegularExpression &keyPattern(){static const QRegularExpression p(R"(\A[a-z][a-z0-9_]{0,31}\z)");return p;}
const QRegularExpression &agentPattern(){
    static const QRegularExpression p(R"(\A(?:AgentMaster|AgentInspector|AgentWorker(?:[2-9]|[1-9][0-9]+)?|AgentWiki|AgentCoder(?:[1-9][0-9]*)?)\z)");
    return p;
}
const QRegularExpression &placeholder(){static const QRegularExpression p(R"(\{\{\s*([^{}]+?)\s*\}\})");return p;}
constexpr qsizetype stateLimit=6000;

bool text(const QJsonObject &object,const QString &key,int limit,bool required,QString &out,QString &error,const QString &where){
    const auto value=object.value(key);
    if(value.isUndefined()){
        if(required){error=where+": "+key+" is required.";return false;}
        return true;
    }
    out=value.toString().trimmed();
    if(!value.isString() || (required && out.isEmpty()) || out.size()>limit){
        error=where+QString(": %1 must be text of 1 to %2 characters.").arg(key).arg(limit);
        return false;
    }
    return true;
}

bool descriptions(const QJsonValue &value,int minimum,int maximum,QJsonObject &out,QString &error,const QString &where){
    if(!value.isObject() || value.toObject().size()<minimum || value.toObject().size()>maximum){
        error=where+QString(" must be an object with %1 to %2 entries.").arg(minimum).arg(maximum);
        return false;
    }
    out=value.toObject();
    for(auto it=out.begin();it!=out.end();++it){
        const QString description=it.value().toString().simplified();
        if(!keyPattern().match(it.key()).hasMatch() || !it.value().isString() || description.isEmpty() || description.size()>200){
            error=where+": "+it.key()+" needs a lowercase name (letters, digits, _; up to 32) and a description of 1 to 200 characters.";
            return false;
        }
        it.value()=description;
    }
    return true;
}
}

bool parse(const QByteArray &json,QList<Profile> &profiles,QString &error){
    QJsonParseError parseError;
    const auto document=QJsonDocument::fromJson(json,&parseError);
    if(parseError.error!=QJsonParseError::NoError || !document.isObject()){
        error="DECISIONI.json must contain a JSON object with a \"profiles\" list.";
        return false;
    }
    const auto value=document.object().value("profiles");
    if(value.isUndefined()){profiles.clear();return true;}
    if(!value.isArray()){error="DECISIONI.json: \"profiles\" must be a list.";return false;}
    return parse(value.toArray(),profiles,error);
}

bool parse(const QJsonArray &array,QList<Profile> &profiles,QString &error){
    profiles.clear();
    QSet<QString> ids;
    static const QSet<QString> known{"id","description","agents","inputs","for_each","state","question","options","output"};
    for(qsizetype i=0;i<array.size();++i){
        const auto object=array.at(i).toObject();
        Profile p;
        p.id=object.value("id").toString();
        const QString where="Profile "+(p.id.isEmpty()?QString("#%1").arg(i+1):p.id);
        if(!array.at(i).isObject() || !idPattern().match(p.id).hasMatch()){
            error=where+": id must be lowercase (letters, digits, _; up to 40), starting with a letter.";return false;
        }
        if(ids.contains(p.id)){error=where+": the id is used twice.";return false;}
        ids.insert(p.id);
        for(auto it=object.begin();it!=object.end();++it)
            if(!known.contains(it.key())){error=where+": unknown field "+it.key()+".";return false;}
        if(!text(object,"description",200,false,p.description,error,where) ||
           !text(object,"state",stateLimit,true,p.state,error,where) ||
           !text(object,"question",300,true,p.question,error,where))return false;
        const auto agents=object.value("agents").toArray();
        if(agents.isEmpty()){error=where+": agents must list at least one agent.";return false;}
        for(const auto &agent:agents){
            if(!agentPattern().match(agent.toString()).hasMatch()){error=where+": unknown agent "+agent.toString()+".";return false;}
            p.agents.append(agent.toString());
        }
        if(object.contains("inputs") && !descriptions(object.value("inputs"),0,8,p.inputs,error,where+": inputs"))return false;
        if(!descriptions(object.value("options"),2,6,p.options,error,where+": options"))return false;
        if(object.contains("for_each")){
            const auto each=object.value("for_each").toObject();
            if(!object.value("for_each").isObject() || each.size()!=1 || !each.value("wiki_notes").isString()){
                error=where+": for_each must be {\"wiki_notes\": \"<regular expression on the note title, empty for all>\"}.";
                return false;
            }
            p.forEachNote=true;
            p.noteFilter=each.value("wiki_notes").toString();
            if(!QRegularExpression(p.noteFilter).isValid()){error=where+": for_each.wiki_notes is not a valid regular expression.";return false;}
        }
        for(auto it=placeholder().globalMatch(p.state);it.hasNext();){
            const QString name=it.next().captured(1);
            if(name.startsWith("file "))continue;
            const bool note=name=="note.title" || name=="note.path" || name=="note.text" || name.startsWith("note.section:");
            if(note && !p.forEachNote){error=where+": {{"+name+"}} needs for_each.";return false;}
            if(!note && !p.inputs.contains(name)){error=where+": {{"+name+"}} is neither an input nor a note field.";return false;}
        }
        const auto output=object.value("output").toObject();
        if(object.contains("output") && !object.value("output").isObject()){error=where+": output must be an object.";return false;}
        static const QSet<QString> outputKeys{"show","score","min_score","top","record"};
        for(auto it=output.begin();it!=output.end();++it)
            if(!outputKeys.contains(it.key())){error=where+": unknown output field "+it.key()+".";return false;}
        if(output.contains("show") && !output.value("show").isBool()){error=where+": output.show must be true or false.";return false;}
        p.output.show=output.value("show").toBool(true);
        for(const auto &option:output.value("score").toArray()){
            if(!p.options.contains(option.toString())){error=where+": output.score names "+option.toString()+", which is not an option.";return false;}
            p.output.score.append(option.toString());
        }
        p.output.minScore=output.value("min_score").toDouble(0);
        p.output.top=output.value("top").toInt(0);
        if(p.output.minScore<0 || p.output.minScore>1 || p.output.top<0 || p.output.top>50){
            error=where+": output.min_score must be 0 to 1 and output.top 0 to 50.";return false;
        }
        p.output.record=output.value("record").toString();
        static const QRegularExpression record(R"(\ATaskFiles/[\p{L}\p{N}][\p{L}\p{N} _.-]{0,79}\.csv\z)");
        if(!p.output.record.isEmpty() && (!record.match(p.output.record).hasMatch() || p.output.record.contains(".."))){
            error=where+": output.record must be a .csv file directly in TaskFiles.";return false;
        }
        if(!p.output.show && p.output.record.isEmpty()){error=where+": with output.show false, set output.record.";return false;}
        profiles.append(p);
    }
    return true;
}

QList<Profile> forAgent(const QList<Profile> &profiles,const QString &actor){
    QList<Profile> out;
    for(const auto &profile:profiles)if(profile.agents.contains(actor))out.append(profile);
    return out;
}

QString checkInput(const Profile &profile,const QJsonObject &input){
    qsizetype total=0;
    for(auto it=profile.inputs.begin();it!=profile.inputs.end();++it){
        const auto value=input.value(it.key());
        if(!value.isString() || value.toString().trimmed().isEmpty())
            return "input."+it.key()+" is required: "+it.value().toString();
        total+=value.toString().size();
    }
    for(auto it=input.begin();it!=input.end();++it)
        if(!profile.inputs.contains(it.key()))return "input."+it.key()+" is not a field of profile "+profile.id+".";
    if(total>8000)return "The input is longer than 8000 characters.";
    return {};
}

QString section(const QString &markdown,const QString &heading){
    const QStringList lines=QString(markdown).replace("\r\n","\n").split('\n');
    QStringList out;
    bool inside=false;
    for(const auto &line:lines){
        if(line.startsWith("## ")){
            if(inside)break;
            inside=line.mid(3).trimmed().startsWith(heading.trimmed(),Qt::CaseInsensitive);
            continue;
        }
        if(inside)out.append(line);
    }
    return out.join('\n').trimmed();
}

QString render(const Profile &profile,const QJsonObject &input,const Note *note){
    QString out;
    qsizetype last=0;
    for(auto it=placeholder().globalMatch(profile.state);it.hasNext();){
        const auto match=it.next();
        out+=profile.state.mid(last,match.capturedStart()-last);
        last=match.capturedEnd();
        const QString name=match.captured(1);
        if(name.startsWith("file "))out+=match.captured(0);
        else if(note && name=="note.title")out+=note->title;
        else if(note && name=="note.path")out+=note->path;
        else if(note && name=="note.text")out+=note->text.trimmed();
        else if(note && name.startsWith("note.section:"))out+=section(note->text,name.mid(13));
        else out+=input.value(name).toString().trimmed();
    }
    out+=profile.state.mid(last);
    if(out.size()>stateLimit)out=out.left(stateLimit-1)+QChar(0x2026);
    return out;
}

double score(const Output &output,const QString &choice,const QJsonObject &probabilities){
    if(output.score.isEmpty())return probabilities.value(choice).toDouble();
    double sum=0;
    for(const auto &option:output.score)sum+=probabilities.value(option).toDouble();
    return sum;
}

namespace{
QString percent(double value){return QString::number(qRound(value*100))+"%";}
QString distribution(const Profile &profile,const QJsonObject &probabilities){
    QStringList parts;
    for(auto it=profile.options.begin();it!=profile.options.end();++it)
        parts.append(it.key()+" "+percent(probabilities.value(it.key()).toDouble()));
    return parts.join(", ");
}
}

QString report(const Profile &profile,QList<Answer> answers){
    const auto failed=std::count_if(answers.begin(),answers.end(),[](const Answer &a){return !a.error.isEmpty();});
    if(!profile.forEachNote){
        const auto &a=answers.value(0);
        if(!a.error.isEmpty())return "The decision model did not answer: "+a.error;
        return QString("Decision %1: %2 (%3).\nProbabilities: %4.")
            .arg(profile.id,a.choice,percent(a.probabilities.value(a.choice).toDouble()),distribution(profile,a.probabilities));
    }
    answers.erase(std::remove_if(answers.begin(),answers.end(),[](const Answer &a){return !a.error.isEmpty();}),answers.end());
    std::stable_sort(answers.begin(),answers.end(),[](const Answer &a,const Answer &b){return a.score>b.score;});
    const QString measure=profile.output.score.isEmpty()?QString("the probability of the chosen option"):profile.output.score.join(" + ");
    QString out=QString("Decision %1 on %2 Wiki notes, ranked by %3").arg(profile.id).arg(answers.size()+failed).arg(measure);
    if(profile.output.minScore>0)out+=", at least "+percent(profile.output.minScore);
    out+=":\n";
    int listed=0;
    for(const auto &a:answers){
        if(a.score<profile.output.minScore || (profile.output.top>0 && listed>=profile.output.top))continue;
        out+=QString("%1. %2 (%3): %4, %5 - %6\n").arg(++listed).arg(a.label,a.path,percent(a.score),a.choice,
            distribution(profile,a.probabilities));
    }
    if(!listed)out+="No note reaches the threshold.\n";
    const qsizetype rest=answers.size()-listed;
    if(rest>0)out+=QString("Not listed: %1 notes below the threshold or beyond the first %2.\n").arg(rest)
        .arg(profile.output.top>0?profile.output.top:listed);
    if(failed)out+=QString("The decision model did not answer for %1 notes.\n").arg(failed);
    return out.trimmed();
}

QString toolDescription(const QList<Profile> &profiles){
    QString out="Ask the local decision model with a profile configured for this project. Pass the profile id and its "
                "input fields as text. Profiles:";
    for(const auto &profile:profiles){
        out+=" "+profile.id+(profile.description.isEmpty()?QString():" ("+profile.description+")");
        QStringList fields;
        for(auto it=profile.inputs.begin();it!=profile.inputs.end();++it)fields.append(it.key()+": "+it.value().toString());
        out+=fields.isEmpty()?QString(", no input;"):", input "+fields.join("; ")+";";
        if(profile.forEachNote)out+=" one answer per Wiki note;";
        if(!profile.output.show)out+=" recorded, not shown to you;";
    }
    out.chop(1);
    return out+".";
}

}
