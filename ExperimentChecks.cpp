#include "ExperimentChecks.h"

#include <QtCore>
#include <cmath>

namespace {
bool numericCell(const QByteArray &bytes,const QString &column,int row,double &actual,QString &error){
    QStringDecoder decoder(QStringDecoder::Utf8,QStringConverter::Flag::Stateless);
    const QString text=decoder.decode(bytes);
    if(decoder.hasError()){
        error="The CSV is not UTF-8.";
        return false;
    }
    QString cell;
    QStringList fields;
    bool quoted=false,closed=false;
    int record=0,columnIndex=-1,headerSize=0;
    for(qsizetype i=0;i<=text.size();++i){
        const bool atEnd=i==text.size();
        const QChar ch=atEnd?QChar('\n'):text.at(i);
        if(quoted && !atEnd){
            if(ch!='"')cell+=ch;
            else if(i+1<text.size() && text.at(i+1)=='"'){cell+='"';++i;}
            else {quoted=false;closed=true;}
            continue;
        }
        const bool recordEnd=ch=='\r' || ch=='\n';
        if(quoted || (closed && ch!=',' && !recordEnd) || (ch=='"' && !cell.isEmpty())){
            error="Invalid CSV quoting.";
            return false;
        }
        if(ch=='"'){quoted=true;continue;}
        if(ch!=',' && !recordEnd){cell+=ch;continue;}
        if(atEnd && cell.isEmpty() && fields.isEmpty() && !closed)break;
        fields.append(cell);
        cell.clear();
        closed=false;
        if(!recordEnd)continue;
        if(record==0){
            columnIndex=fields.indexOf(column);
            headerSize=fields.size();
            if(columnIndex<0 || fields.lastIndexOf(column)!=columnIndex){
                error="The CSV header must contain the requested column exactly once.";
                return false;
            }
        }else if(record==row){
            bool parsed=false;
            if(fields.size()==headerSize)actual=fields.at(columnIndex).trimmed().toDouble(&parsed);
            if(parsed && std::isfinite(actual))return true;
            error="The requested CSV cell is missing or is not a finite number.";
            return false;
        }
        fields.clear();
        ++record;
        if(ch=='\r' && i+1<text.size() && text.at(i+1)=='\n')++i;
    }
    error="The requested CSV data row is missing.";
    return false;
}
}

bool ExperimentChecks::validArtifactName(const QString &name){
    static const QRegularExpression simple(R"(\A[A-Za-z0-9_-][A-Za-z0-9_.-]{0,95}\.[A-Za-z0-9]+\z)");
    static const QRegularExpression reserved(R"(\A(CON|PRN|AUX|NUL|COM[0-9]|LPT[0-9])\.)",
        QRegularExpression::CaseInsensitiveOption);
    return simple.match(name).hasMatch() && !reserved.match(name).hasMatch();
}

QString ExperimentChecks::validate(const QJsonValue &checks){
    if(checks.isUndefined())return {};
    if(!checks.isArray() || checks.toArray().size()>20)return "checks must be an array of at most 20 entries.";
    const auto entries=checks.toArray();
    for(qsizetype i=0;i<entries.size();++i){
        const auto item=entries.at(i).toObject();
        const QString type=item.value("type").toString();
        const QString file=item.value("file").toString();
        bool valid=false;
        if(type=="summary_equals"){
            const auto expected=item.value("expected").toString();
            valid=item.size()==2 && !expected.isEmpty() && expected.size()<=10000;
        }else if(type=="artifact_exists"){
            valid=item.size()==2 && validArtifactName(file);
        }else if(type=="csv_number"){
            const auto col=item.value("column").toString();
            const auto row=item.value("row").toInt();
            const auto expected=item.value("expected").toDouble(qQNaN());
            const auto tolerance=item.value("tolerance").toDouble(qQNaN());
            valid=item.size()==6 && validArtifactName(file) && file.endsWith(".csv",Qt::CaseInsensitive) &&
                !col.isEmpty() && col.size()<=256 && row>0 && row<=65536 &&
                std::isfinite(expected) && std::isfinite(tolerance) && tolerance>=0;
        }
        if(!valid)return QString("Invalid experiment check %1. Use summary_equals, artifact_exists or csv_number with their required fields.")
            .arg(i+1);
    }
    return {};
}

// Apply the requested checks to the saved summary and captured artifacts. A task can complete without a verified verdict.
QJsonObject ExperimentChecks::evaluate(const QJsonArray &checks,const QString &summary,
        const std::function<bool(const QString &,QByteArray &,QString &)> &readArtifact){
    QJsonArray results;
    bool allPassed=true;
    for(const auto &value:checks){
        auto item=value.toObject();
        const QString type=item.value("type").toString();
        QString error;
        if(type=="summary_equals"){
            if(summary!=item.value("expected").toString())error="The final summary differs from the expected text.";
        }else{
            QByteArray bytes;
            if(readArtifact(item.value("file").toString(),bytes,error) && type=="csv_number"){
                double actual=0;
                if(numericCell(bytes,item.value("column").toString(),item.value("row").toInt(),actual,error)){
                    item["actual"]=actual;
                    if(std::abs(actual-item.value("expected").toDouble())>item.value("tolerance").toDouble())
                        error="The measured value is outside the tolerance.";
                }
            }
        }
        item["passed"]=error.isEmpty();
        if(!error.isEmpty())item["reason"]=error;
        allPassed &= error.isEmpty();
        results.append(item);
    }
    return {{"verdict",checks.isEmpty()?"unverified":allPassed?"passed":"failed"},{"checks",results}};
}
