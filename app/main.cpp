/* Owner: shared. Hosts the three member panels and the daemon supervisor. */
#include "supervisor.h"
#include "../module1-242763/gui/lock_panel.h"
#include "../module2-242838/gui/txn_panel.h"
#include "../module3-242748/gui/query_panel.h"
#include <QtWidgets>
#include <QDir>
#include <csignal>
#include <cstdio>
static volatile sig_atomic_t interrupted;
static void on_interrupt(int) { interrupted=1; }
class Window : public QMainWindow {
    Supervisor *supervisor;
    QTabWidget *tabs;
    LockPanel *locks;
    TxnPanel *transactions;
    QueryPanel *queries;
    QPlainTextEdit *logView;
    QLabel *statusLabels[3];
    QList<QAction *> scenarios;
    unsigned nextId=1000, traceId=0;
    unsigned killOwner=0, killWaiter=0;
    int traceStage=0;
    bool resetPending=false, quitPending=false, selfTest=false, sawWait=false, sawDeadlock=false, sawPreempt=false, traceComplete=false, captureCycle=false, killCaptured=false;
    QString snapshotDir;
    QTimer *pollTimer;
public:
    Window(bool test, QString snapshots) : selfTest(test), snapshotDir(std::move(snapshots)) {
        supervisor=new Supervisor(this);
        auto control=[this](int module) { return [this,module](const QString &s) {
            if (!supervisor->command(module,s)) append("Command unavailable: "+s);
        }; };
        auto submit=[this](const QString &s){return add(s);};
        tabs=new QTabWidget(this);
        locks=new LockPanel(control(0),tabs);
        transactions=new TxnPanel(control(1),submit,tabs);
        queries=new QueryPanel(control(2),submit,tabs);
        tabs->addTab(locks,"Lock Table"); tabs->addTab(transactions,"Transactions");
        tabs->addTab(queries,"Query Console"); setCentralWidget(tabs);
        auto *menu=menuBar()->addMenu("Project");
        auto *start=menu->addAction("Start all"), *stop=menu->addAction("Stop all"), *reset=menu->addAction("Reset data");
        connect(start,&QAction::triggered,this,[this]{supervisor->startAll();});
        connect(stop,&QAction::triggered,this,[this]{supervisor->stopAll();});
        connect(reset,&QAction::triggered,this,[this]{
            resetPending=true;
            if (supervisor->running()) supervisor->stopAll();
            else { resetPending=false; resetPanels(); supervisor->startAll(); }
        });
        auto *bar=addToolBar("Scenarios"); bar->setMovable(false);
        const QStringList titles={"Run lock conflict","Run deadlock","Run RR demo","Run FIFO vs LRU demo","Run kill recovery"};
        for (int i=0;i<titles.size();++i) {
            auto *a=bar->addAction(titles[i]); scenarios.append(a); a->setEnabled(false);
            connect(a,&QAction::triggered,this,[this,i]{scenario(i);});
        }
        auto *dock=new QDockWidget("Shared log",this);
        logView=new QPlainTextEdit(dock); logView->setReadOnly(true); logView->setMaximumBlockCount(1000);
        dock->setWidget(logView); addDockWidget(Qt::BottomDockWidgetArea,dock); dock->setMaximumHeight(155);
        menuBar()->addMenu("View")->addAction(dock->toggleViewAction());
        const QStringList names={"lockd","schedd","queryd"};
        for (int i=0;i<3;++i) {
            statusLabels[i]=new QLabel(names[i]+": down",this);
            statusBar()->addPermanentWidget(statusLabels[i]); setStatus(i,false);
        }
        supervisor->log=[this](const QString &s){append(s);};
        supervisor->status=[this](int i,bool up){setStatus(i,up);};
        supervisor->event=[this](const QStringList &e){onEvent(e);};
        supervisor->line=[this](int i,const QString &s){onLine(i,s);};
        supervisor->ready=[this]{onReady();};
        supervisor->stopped=[this]{
            for (auto *a:scenarios) a->setEnabled(false);
            if (quitPending) { QApplication::quit(); return; }
            if (resetPending) { resetPending=false; resetPanels(); supervisor->startAll(); }
        };
        pollTimer=new QTimer(this);
        connect(pollTimer,&QTimer::timeout,this,[this]{
            if (interrupted && !quitPending) { quitPending=true; supervisor->stopAll(); }
            if (supervisor->running()) supervisor->command(0,"DUMP");
        });
        pollTimer->start(500);
        setWindowTitle("G13 Database Lock Manager"); resize(1100,760);
        QTimer::singleShot(0,this,[this]{supervisor->startAll();});
    }
protected:
    void closeEvent(QCloseEvent *e) override {
        e->ignore(); quitPending=true; supervisor->stopAll();
    }
private:
    void append(const QString &s) { if (logView) logView->appendPlainText(s); }
    void setStatus(int i,bool up) {
        const QStringList names={"lockd","schedd","queryd"};
        statusLabels[i]->setText(names[i]+(up?": up":": down"));
        statusLabels[i]->setStyleSheet(up?"color:#25834b;padding:3px":"color:#a94d43;padding:3px");
    }
    void resetPanels() { locks->reset(); transactions->reset(); queries->reset(); traceStage=0; append("Data reset"); }
    unsigned add(QString script) {
        if (!supervisor->running()) { append("Start all modules before adding a transaction"); return 0; }
        script.replace('\n',' '); script.replace('\r',' ');
        unsigned id=nextId++;
        if (!supervisor->command(1,QString("ADD %1 %2").arg(id).arg(script))) return 0;
        return id;
    }
    QString readMany(int row,int n) {
        QString s="BEGIN; ";
        for (int i=0;i<n;++i) s+=QString("SELECT * FROM accounts WHERE id = %1; ").arg(row);
        return s+"COMMIT;";
    }
    QString writeMany(int first,int second) {
        QString s=QString("BEGIN; UPDATE accounts SET bal = bal + 1 WHERE id = %1; ").arg(first);
        for (int i=0;i<10;++i) s+=QString("SELECT * FROM accounts WHERE id = %1; ").arg(first);
        return s+QString("UPDATE accounts SET bal = bal + 1 WHERE id = %1; COMMIT;").arg(second);
    }
    void scenario(int which) {
        if (!supervisor->running()) return;
        if (which==0) {
            tabs->setCurrentWidget(locks); supervisor->command(0,"MODE detect");
            QString hold="BEGIN; UPDATE accounts SET bal = bal + 1 WHERE id = 1; ";
            for (int i=0;i<12;++i) hold+="SELECT * FROM accounts WHERE id = 1; ";
            add(hold+"COMMIT;"); add("BEGIN; UPDATE accounts SET bal = bal + 1 WHERE id = 1; COMMIT;");
        } else if (which==1) {
            tabs->setCurrentWidget(locks); supervisor->command(0,"MODE detect");
            supervisor->command(1,"MODE rr"); supervisor->command(1,"QUANTUM 3");
            add(writeMany(1,2)); add(writeMany(2,1));
        } else if (which==2) {
            tabs->setCurrentWidget(transactions); supervisor->command(1,"MODE rr"); supervisor->command(1,"QUANTUM 3");
            for (int i=1;i<=5;++i) add(readMany(i,10));
        } else if (which==3) {
            tabs->setCurrentWidget(queries); traceStage=1;
            supervisor->command(2,"MODE fifo"); supervisor->command(2,"SIZE 4");
        } else {
            tabs->setCurrentWidget(transactions);
            supervisor->command(1,"HOLD 10000");
            killOwner=add("BEGIN; UPDATE accounts SET bal = bal + 7 WHERE id = 1; COMMIT;");
            killWaiter=add("BEGIN; UPDATE accounts SET bal = bal + 1 WHERE id = 1; COMMIT;");
            append(QString("Select T%1 and press Kill selected to release the waiting writer").arg(killOwner));
        }
    }
    void onReady() {
        transactions->reset();
        for (auto *a:scenarios) a->setEnabled(true);
        append("All modules ready"); puts("GUI READY"); fflush(stdout);
        if (selfTest) {
            QTimer::singleShot(300,this,[this]{scenario(0);});
            QTimer::singleShot(1700,this,[this]{snapshot("lock-table",locks);});
            QTimer::singleShot(4000,this,[this]{scenario(1);});
            QTimer::singleShot(10000,this,[this]{scenario(2);});
            QTimer::singleShot(11200,this,[this]{snapshot("transactions",transactions);});
            QTimer::singleShot(16000,this,[this]{scenario(3);});
            QTimer::singleShot(18000,this,[this]{snapshot("query-console",queries);});
            QTimer::singleShot(23000,this,[this]{scenario(4);});
            QTimer::singleShot(30000,this,[this]{
                printf("GUI SELFTEST %s\n",sawWait && sawDeadlock && sawPreempt && traceComplete && killCaptured?"PASS":"FAIL"); fflush(stdout);
            });
        }
    }
    void snapshot(const QString &name,QWidget *panel) {
        if (snapshotDir.isEmpty()) return;
        tabs->setCurrentWidget(panel); QDir().mkpath(snapshotDir);
        grab().save(QDir(snapshotDir).filePath(name+".png"));
    }
    void onEvent(const QStringList &e) {
        if (e.size()!=5) return;
        locks->consume(e); transactions->consume(e); queries->consume(e);
        if ((e[0]=="M1" && (e[1]=="RELEASE" || e[1]=="CLEANUP" || e[1]=="DEADLOCK")) ||
            (e[0]=="M3" && (e[1]=="ROLLBACK_ROW" || e[1]=="ROLLBACK")) ||
            (e[0]=="M2" && (e[1]=="KILL" || e[1]=="COMMITTING"))) {
            auto fmtRid=[](qulonglong rid){
                const QStringList names={"?","accounts","employees","inventory"};
                unsigned tbl=unsigned(rid>>32), key=unsigned(rid);
                QString name=tbl<unsigned(names.size())?names[int(tbl)]:QString::number(tbl);
                return key==UINT32_MAX?name+" / table":QString("table %1 row %2").arg(name).arg(key);
            };
            QString detail;
            if (e[0]=="M3" && e[1]=="ROLLBACK_ROW")
                detail=QString(" table %1 row %2").arg(e[3],e[4]);
            else if (e[0]=="M1" && (e[1]=="RELEASE" || e[1]=="DEADLOCK"))
                detail=" "+fmtRid(e[3].toULongLong());
            else
                detail=QString(" %1 %2").arg(e[3],e[4]);
            append(e[0]+" "+e[1]+" T"+e[2]+detail);
        }
        if (e[0]=="M1" && e[1]=="WAIT") sawWait=true;
        if (selfTest && e[0]=="M1" && e[1]=="WAIT" && e[2].toUInt()==killWaiter)
            QTimer::singleShot(300,this,[this]{supervisor->command(1,QString("KILL %1").arg(killOwner));});
        if (selfTest && e[0]=="M1" && e[1]=="RELEASE" && e[2].toUInt()==killOwner) {
            killCaptured=true;
            QTimer::singleShot(200,this,[this]{
                transactions->selectTransaction(killOwner); snapshot("kill-recovery",transactions);
            });
        }
        if (e[0]=="M1" && e[1]=="DEADLOCK") { sawDeadlock=true; captureCycle=selfTest; }
        if (e[0]=="M1" && e[1]=="SNAP_END" && captureCycle) {
            captureCycle=false; snapshot("deadlock",locks);
        }
        if (e[0]=="M2" && e[1]=="PREEMPT") sawPreempt=true;
        if (e[0]=="M3" && e[1]=="POOL_RESET" && traceStage) {
            if (traceStage==1 || traceStage==3) {
                traceStage++; traceId=queries->runTrace(false);
            }
        }
        if (e[0]=="M2" && e[1]=="COMMIT" && e[2].toUInt()==traceId && traceStage) {
            auto c=queries->counters();
            append(QString("%1 trace: %2 hits, %3 misses").arg(traceStage==2?"FIFO":"LRU").arg(c.first).arg(c.second));
            if (traceStage==2) {
                traceStage=3; supervisor->command(2,"MODE lru"); supervisor->command(2,"SIZE 4");
            } else { traceStage=0; traceId=0; traceComplete=true; }
        }
    }
    void onLine(int i,const QString &line) {
        if (i==1 && line.startsWith("ROWS ")) {
            QStringList fields=line.split(' ');
            if (fields.size()>=4) queries->rows(fields[1].toULongLong(),fields.mid(3).join(" "));
        }
    }
};
int main(int argc,char **argv) {
    struct sigaction sa={}; sa.sa_handler=on_interrupt; sigemptyset(&sa.sa_mask);
    if (sigaction(SIGINT,&sa,nullptr)<0 || sigaction(SIGTERM,&sa,nullptr)<0) return 1;
    sa.sa_handler=SIG_IGN; if (sigaction(SIGPIPE,&sa,nullptr)<0) return 1;
    QApplication app(argc,argv); app.setQuitOnLastWindowClosed(false);
    QStringList args=app.arguments(); bool test=args.contains("--self-test"); QString dir;
    int i=args.indexOf("--snapshots"); if (i>=0 && i+1<args.size()) dir=args[i+1];
    Window window(test,dir); window.show(); return app.exec();
}
