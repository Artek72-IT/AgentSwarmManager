// Checks the recurring task rules (RecurringSchedule.cpp): next run on the grid, input validation, start handling.
// Usage: RecurringScheduleTest.exe   (prints one line per failed check and the count of passed checks)
#include "../../RecurringSchedule.h"
#include <QCoreApplication>
#include <QMap>
#include <cstdio>

namespace{

int passed=0, failed=0;

void expect(bool ok,const QString &what){
    if(ok){++passed;return;}
    ++failed;
    std::printf("FAIL  %s\n",qPrintable(what));
}

QDateTime utc(const QString &text){return QDateTime::fromString(text,Qt::ISODate).toUTC();}

}

int main(int argc,char **argv){
    QCoreApplication app(argc,argv);
    using namespace Recurring;
    const auto now=utc("2026-12-14T10:00:00Z");

    {   // Next run on the grid: future runs stay, past ones move to the first slot after now, missed runs are skipped.
        expect(nextRun(utc("2026-12-14T11:00:00Z"),60,now)==utc("2026-12-14T11:00:00Z"),"future run unchanged");
        expect(nextRun(utc("2026-12-14T10:00:00Z"),60,now)==utc("2026-12-14T11:00:00Z"),"run due now moves one step");
        expect(nextRun(utc("2026-12-14T07:30:00Z"),60,now)==utc("2026-12-14T10:30:00Z"),"three missed runs skipped");
        expect(nextRun(utc("2026-12-10T08:00:00Z"),24*60,now)==utc("2026-12-15T08:00:00Z"),"daily grid keeps its time");
    }
    {   // A valid schedule: defaults, start now, enabled, project budget.
        Schedule s;
        const auto error=parse(QJsonObject{{"name","  Report  giornaliero "},{"markdown","Scrivi il report."},{"every_minutes",1440}},now,s);
        expect(error.isEmpty(),"valid schedule: "+error);
        expect(s.name=="Report giornaliero","name simplified: "+s.name);
        expect(s.nextUtc==now && s.enabled && s.tokenBudget==0 && s.id.isEmpty(),"defaults: first run now");
    }
    {   // Start: future kept, a minute ago still runs now, older moves forward on its grid; offsets and local time read.
        Schedule s;
        parse(QJsonObject{{"name","a"},{"markdown","m"},{"every_minutes",60},{"start","2026-12-14T12:15:00Z"}},now,s);
        expect(s.nextUtc==utc("2026-12-14T12:15:00Z"),"future start kept");
        parse(QJsonObject{{"name","a"},{"markdown","m"},{"every_minutes",60},{"start","2026-12-14T09:59:00Z"}},now,s);
        expect(s.nextUtc==utc("2026-12-14T09:59:00Z"),"start a minute ago runs now");
        parse(QJsonObject{{"name","a"},{"markdown","m"},{"every_minutes",1440},{"start","2026-12-14T08:00:00Z"}},now,s);
        expect(s.nextUtc==utc("2026-12-15T08:00:00Z"),"past daily start moves to tomorrow");
        parse(QJsonObject{{"name","a"},{"markdown","m"},{"every_minutes",60},{"start","2026-12-14T13:00:00+01:00"}},now,s);
        expect(s.nextUtc==utc("2026-12-14T12:00:00Z"),"offset read");
        parse(QJsonObject{{"name","a"},{"markdown","m"},{"every_minutes",60},{"start","2027-01-01T08:00"}},now,s);
        expect(s.nextUtc==QDateTime(QDate(2027,1,1),QTime(8,0)).toUTC(),"time without offset is local");
    }
    {   // Rejected input.
        Schedule s;
        const QJsonObject base{{"name","a"},{"markdown","m"},{"every_minutes",60}};
        auto with=[&](const QString &key,const QJsonValue &value){auto o=base;o[key]=value;return parse(o,now,s);};
        expect(!with("every_minutes",4).isEmpty(),"interval below 5 minutes");
        expect(!with("every_minutes",60.5).isEmpty(),"fractional interval");
        expect(!with("every_minutes","60").isEmpty(),"interval as text");
        expect(!with("name","").isEmpty(),"empty name");
        expect(!with("markdown","  ").isEmpty(),"empty assignment");
        expect(!with("start","domani").isEmpty(),"invalid start");
        expect(!with("enabled","yes").isEmpty(),"enabled not boolean");
        expect(!with("token_budget",-1).isEmpty(),"negative budget");
        expect(!with("id","42").isEmpty(),"invalid id");
        expect(!with("color","red").isEmpty(),"unknown field");
        expect(with("id","0b1c2d3e-0000-4000-8000-000000000001").isEmpty() && s.id=="0b1c2d3e-0000-4000-8000-000000000001","id kept");
        expect(with("enabled",false).isEmpty() && !s.enabled,"disabled schedule");
    }
    {   // Interval descriptions.
        expect(describe(30)=="every 30 min" && describe(60)=="every hour" && describe(180)=="every 3 h" &&
               describe(1440)=="every day" && describe(2880)=="every 2 days" && describe(10080)=="every week","describe");
    }

    {   // {{file TaskFiles/...}}: replaced by the file at each run; missing, empty, outside TaskFiles or too many refused.
        const QMap<QString,QString> files{{"titoli.md","AAA\nBBB\n"},{"vuoto.md"," \n"},{"sub/a.md","x"},
                                         {"lungo.md",QString(maximumIncludeCharacters+1,'a')}};
        const auto read=[&](const QString &name,QString &text){
            if(!files.contains(name))return false;
            text=files[name];return true;
        };
        QString out;
        expect(includeFiles("Documenta:\n{{file TaskFiles/titoli.md}}\nFine.",read,out).isEmpty() &&
               out=="Documenta:\nAAA\nBBB\nFine.","file included: "+out);
        expect(includeFiles("{{ file TaskFiles/sub/a.md }} e {{file TaskFiles/titoli.md}}",read,out).isEmpty() &&
               out=="x e AAA\nBBB","two files, spaces and a subfolder: "+out);
        expect(includeFiles("Nessun segnaposto {{altro}}.",read,out).isEmpty() && out=="Nessun segnaposto {{altro}}.","no placeholder");
        expect(includeFiles("{{file TaskFiles/manca.md}}",read,out).contains("missing"),"missing file refused");
        expect(includeFiles("{{file TaskFiles/vuoto.md}}",read,out).contains("empty"),"empty file refused");
        expect(includeFiles("{{file TaskFiles/lungo.md}}",read,out).contains("longer"),"long file refused");
        expect(!includeFiles("{{file TaskFiles/../db.sqlite}}",read,out).isEmpty(),"parent folder refused");
        expect(!includeFiles("{{file TaskFiles/.hidden}}",read,out).isEmpty(),"hidden name refused");
        expect(!includeFiles("{{file C:/x.md}}",read,out).isEmpty(),"path outside TaskFiles refused");
        expect(!includeFiles("{{file TaskFiles\\x.md}}",read,out).isEmpty(),"backslash refused");
        expect(!includeFiles(QString("{{file TaskFiles/titoli.md}}").repeated(maximumIncludes+1),read,out).isEmpty(),"too many placeholders");
    }

    std::printf("%d/%d checks passed\n",passed,passed+failed);
    return failed?1:0;
}
