#pragma once

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QUrl>

inline QString agentCommandSummary(const QString &operation){
    static const QHash<QString,QString> summaries{
        {"read_file","Legge un file del progetto."},{"list_files","Elenca i file del progetto."},
        {"write_file","Salva un file."},{"apply_patch","Modifica un file."},
        {"search_text","Cerca testo nei file."},{"verify_file","Verifica un file."},
        {"verify_html","Verifica una pagina HTML."},{"read_page","Legge una pagina web."},{"estimate","Chiede una stima al modello decisionale locale."},
        {"decide","Interroga il modello decisionale con un profilo del progetto."},
        {"read_progress","Consulta lo stato del progetto."},{"record_progress","Registra un aggiornamento del progetto."},
        {"read_card","Legge una scheda del progetto."},{"write_card","Salva una scheda del progetto."},
        {"recall","Recupera un passaggio precedente."},{"search_wiki","Cerca nella wiki."},
        {"read_wiki","Legge una scheda della wiki."},{"read_wiki_source","Legge la fonte di una scheda."},
        {"publish_wiki","Pubblica una scheda nella wiki."},{"list_tools","Consulta il catalogo dei tool."},
        {"tool_guide","Consulta la guida di un tool."},{"run_tool","Chiede di eseguire un tool approvato."},
        {"run_python","Chiede di eseguire un tool Python."},{"run_cpp","Chiede di eseguire un tool C++."},
        {"check_package","Verifica un pacchetto Python."},{"install_package","Chiede di installare un pacchetto Python."},
        {"delegate_task","Delega un incarico a un altro agente."},{"delegate_parallel","Delega più incarichi che girano insieme."},{"submit_python","Invia codice Python in revisione."},
        {"invia_script","Invia il sorgente per l'esecuzione di uno script Python o di un programma C++."},
        {"submit_script","Invia uno script in revisione."},{"submit_cpp_file","Invia un file C++ in revisione."},
        {"compile_cpp","Chiede la revisione e compilazione di codice C++."},
        {"build_revision","Chiede di compilare una revisione approvata."},
        {"review_source","Invia un verdetto di revisione."},{"finish_task","Chiede di chiudere il task."},
        {"return_result","Restituisce il risultato del proprio incarico."},{"report_blocked","Segnala un blocco."}
    };
    const auto description=summaries.value(operation);
    return description.isEmpty()?"Invia una richiesta a Manager.":operation+" — "+description;
}

inline QString agentCommandDetails(const QJsonObject &args){
    QStringList details;
    const auto add=[&](const QString &label,QString text,int limit=240){
        text=text.simplified();
        if(text.isEmpty())return;
        if(text.size()>limit){
            const qsizetype end=text.at(limit-1).isHighSurrogate()?limit-1:limit;
            text=text.left(end)+QChar(0x2026);
        }
        details.append(label+": "+text);
    };
    const auto value=[&](const char *key){
        const auto item=args.value(key);
        if(item.isDouble())return QString::number(item.toDouble());
        if(item.isBool())return item.toBool()?QString("sì"):QString("no");
        return item.toString();
    };
    add("Destinatario",value("agent"));
    add("Incarico",value("task"),800);
    add("Nome",value("name"));
    add("Percorso",value("path"));
    add("Ricerca",value("query"));
    add("Filtro",value("filter"));
    const QString scope=value("scope");
    add("Ambito",scope=="project"?"documenti del progetto":scope=="task"?"file del task":scope=="all"?"tutti i file":scope);
    add("Passaggio",value("step"));
    add("Posizione",value("offset"));
    add("Lunghezza",value("length"));
    add("Pacchetto",value("package"));
    add("Versione",value("version"));
    const auto url=QUrl(value("url"));
    if(url.isValid() && (url.scheme()=="http" || url.scheme()=="https"))
        add("Pagina",url.toDisplayString(QUrl::RemoveUserInfo|QUrl::RemoveQuery|QUrl::RemoveFragment));
    QStringList documents;
    for(const auto &item:args.value("documents").toArray())
        if(item.isString())documents.append(item.toString());
    add("Documenti",documents.join(", "),400);
    const auto files=args.value("files").toObject();
    QStringList inputs;
    for(auto it=files.begin();it!=files.end();++it)
        if(it.value().isString())inputs.append(it.key()+" → "+it.value().toString());
    add("File in ingresso",inputs.join(", "),400);
    add("Input",value("input"));
    add("Salva in",value("output"));
    add("Testo da salvare",value("text"));
    add("Cerca nel file",value("before"));
    add("Sostituisci con",args.contains("after") && value("after").isEmpty()?QString("(rimuovi il testo)"):value("after"));
    add("Testo atteso",args.contains("contains")?value("contains"):value("expected_text"));
    add("Nota",value("note"));
    add("Resoconto",value("resoconto"));
    add("Riepilogo",value("summary"),400);
    add("Motivo",value("reason"),400);
    add("Punteggio",value("score"));
    add("Violazione",value("violation"));
    add("Richiesta",args.contains("messaggio")?value("messaggio"):value("message"));
    return details.join('\n');
}

inline QString managerReplySummary(const QString &outcome){
    static const QHash<QString,QString> summaries{
        {"ok","Richiesta completata."},{"failed","Richiesta non riuscita."},{"rejected","Richiesta rifiutata."},
        {"blocked","Il task è bloccato."},{"paused","In attesa di autorizzazione."},
        {"continued","Richiesta autorizzata."},{"delegated","Incarico inoltrato."},
        {"received","Risposta ricevuta."},{"forwarded","Risultato inoltrato al Master."},
        {"accepted","Chiusura del task accettata."},{"revision","Richiesta una revisione."},
        {"review","Verdetto registrato."},{"review_pending","Richiesta inoltrata in revisione."}
    };
    return summaries.value(outcome);
}
