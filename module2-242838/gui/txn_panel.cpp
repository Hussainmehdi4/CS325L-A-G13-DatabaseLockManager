/* Owner: Muhammad Ehtisham. Scheduling view, Gantt chart and script entry. */
#include "txn_panel.h"
#include <QElapsedTimer>
#include <QScrollArea>
#include <algorithm>
#include <utility>
namespace {
struct Slice { qulonglong id; qint64 start, end; };
struct Mark { qulonglong id; qint64 time; QString kind; };
class Gantt : public QWidget {
public:
    QElapsedTimer clock;
    QVector<Slice> slices;
    QVector<Mark> marks;
    QMap<qulonglong,qint64> running;
    explicit Gantt(QWidget *p) : QWidget(p) {
        setMinimumHeight(150); clock.start();
        auto *timer=new QTimer(this); connect(timer,&QTimer::timeout,this,[this]{if (!running.isEmpty()) update();});
        timer->start(200);
    }
    void event(qulonglong id, const QString &kind) {
        qint64 now=clock.elapsed();
        if (kind=="RUNNING") running[id]=now;
        else if (kind=="PREEMPT" || kind=="BLOCKED" || kind=="COMMIT" || kind=="ABORT") {
            if (running.contains(id)) { slices.append({id,running.take(id),now}); }
            if (kind!="BLOCKED") marks.append({id,now,kind});
        } else if (kind=="RESTART") marks.append({id,now,kind});
        if (slices.size()>500) slices.remove(0,slices.size()-500);
        if (marks.size()>500) marks.remove(0,marks.size()-500);
        update();
    }
    void clear() { slices.clear(); marks.clear(); running.clear(); clock.restart(); update(); }
protected:
    void paintEvent(QPaintEvent *) override {
        QPainter p(this); p.setRenderHint(QPainter::Antialiasing); p.fillRect(rect(),palette().base());
        QSet<qulonglong> ids;
        for (auto s:slices) ids.insert(s.id);
        for (auto it=running.cbegin();it!=running.cend();++it) ids.insert(it.key());
        auto list=ids.values(); std::sort(list.begin(),list.end());
        if (list.isEmpty()) { p.drawText(rect(),Qt::AlignCenter,"Running slices appear here"); return; }
        qint64 end=qMax<qint64>(1000,clock.elapsed()), begin=qMax<qint64>(0,end-30000);
        // VIVA: reserve 24 px below the last row so the time axis never overlaps it.
        int needed=qMax(150, 4 + list.size()*20 + 28);
        if (minimumHeight()!=needed) setMinimumHeight(needed);
        double scale=qMax(1,width()-75)/double(end-begin), row=qMax(18,(height()-28)/list.size());
        auto x=[&](qint64 t){return 65+qMax<qint64>(0,t-begin)*scale;};
        auto y=[&](qulonglong id){return 4+list.indexOf(id)*row;};
        for (auto id:list) {
            p.setPen(palette().text().color()); p.drawText(QRectF(0,y(id),60,row),Qt::AlignCenter,QString("T%1").arg(id));
            p.setPen(QColor("#c6cbd1")); p.drawLine(QPointF(65,y(id)+row),QPointF(width(),y(id)+row));
        }
        auto draw=[&](qulonglong id,qint64 a,qint64 b) {
            if (b<begin || !list.contains(id)) return;
            p.fillRect(QRectF(x(a),y(id)+2,qMax(2.0,x(b)-x(a)),row-4),QColor("#4a91c7"));
        };
        for (auto s:slices) draw(s.id,s.start,s.end);
        for (auto it=running.cbegin();it!=running.cend();++it) draw(it.key(),it.value(),end);
        // VIVA: marker colors distinguish a time slice ending from an abort or restart.
        for (auto m:marks) if (m.time>=begin && list.contains(m.id)) {
            p.setPen(QPen(m.kind=="ABORT"?Qt::red:m.kind=="RESTART"?QColor("#2e9d60"):QColor("#e29828"),2));
            p.drawLine(QPointF(x(m.time),y(m.id)),QPointF(x(m.time),y(m.id)+row));
        }
        p.setPen(palette().text().color()); p.drawText(65,height()-3,QString("%1 – %2 ms").arg(begin).arg(end));
    }
};
}
TxnPanel::TxnPanel(std::function<void(const QString &)> control,
                   std::function<unsigned(const QString &)> submit, QWidget *parent)
    : QWidget(parent), send(std::move(control)), add(std::move(submit)) {
    auto *layout=new QVBoxLayout(this);
    auto *settings=new QHBoxLayout;
    policy=new QComboBox(this); policy->addItems({"RR","SJF"});
    quantum=new QSpinBox(this); quantum->setRange(1,1000); quantum->setValue(3);
    settings->addWidget(new QLabel("Policy",this)); settings->addWidget(policy);
    settings->addWidget(new QLabel("Quantum",this)); settings->addWidget(quantum);
    average=new QLabel("Average wait 0 ms",this); settings->addWidget(average); settings->addStretch();
    layout->addLayout(settings);
    connect(policy,&QComboBox::currentTextChanged,this,[this](const QString &v){send("MODE "+v.toLower());});
    connect(quantum,&QSpinBox::valueChanged,this,[this](int v){send("QUANTUM "+QString::number(v));});
    auto *split=new QSplitter(Qt::Vertical,this); layout->addWidget(split,1);
    auto *upper=new QWidget(split); auto *ul=new QHBoxLayout(upper);
    ready=new QListWidget(upper); ready->setMaximumWidth(150);
    table=new QTableWidget(0,3,upper); table->setHorizontalHeaderLabels({"Transaction","State","Attempt"});
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch); table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    ul->addWidget(ready); ul->addWidget(table,1);
    gantt=new Gantt(split);
    auto *ganttScroll=new QScrollArea(split);
    ganttScroll->setWidget(gantt); ganttScroll->setWidgetResizable(true);
    split->addWidget(upper); split->addWidget(ganttScroll);
    split->setStretchFactor(0,1); split->setStretchFactor(1,1);
    auto *entry=new QHBoxLayout;
    auto *form=new QVBoxLayout;
    templates=new QComboBox(this); templates->addItems({"Balance transfer","Read account","Update inventory"});
    script=new QPlainTextEdit(this); script->setMaximumHeight(95);
    auto fill=[this](int i) {
        const QStringList examples={
          "BEGIN; UPDATE accounts SET bal = bal - 5 WHERE id = 1; UPDATE accounts SET bal = bal + 5 WHERE id = 2; COMMIT;",
          "BEGIN; SELECT * FROM accounts WHERE id = 1; COMMIT;",
          "BEGIN; UPDATE inventory SET quantity = quantity + 1 WHERE id = 1; COMMIT;"};
        script->setPlainText(examples[i]);
    };
    connect(templates,&QComboBox::currentIndexChanged,this,fill); fill(0);
    form->addWidget(templates); form->addWidget(script); entry->addLayout(form,1);
    auto *buttons=new QVBoxLayout;
    auto *run=new QPushButton("Add transaction",this), *random=new QPushButton("Add 10 random",this);
    kill=new QPushButton("Kill selected",this); kill->setEnabled(false);
    protect=new QCheckBox("Protect commit",this);
    buttons->addWidget(run); buttons->addWidget(random); buttons->addWidget(kill); buttons->addWidget(protect);
    entry->addLayout(buttons); layout->addLayout(entry);
    recoveryLog=new QPlainTextEdit(this); recoveryLog->setReadOnly(true);
    recoveryLog->setMaximumBlockCount(200); recoveryLog->setMaximumHeight(80);
    layout->addWidget(new QLabel("Recovery events",this)); layout->addWidget(recoveryLog);
    connect(table,&QTableWidget::itemSelectionChanged,this,[this]{
        int row=table->currentRow();
        auto *item= row>=0 ? table->item(row,0) : nullptr;
        kill->setEnabled(item && states.value(item->text().toULongLong())!="COMMITTED" &&
                         states.value(item->text().toULongLong())!="ABORTED");
    });
    connect(kill,&QPushButton::clicked,this,[this]{
        int row=table->currentRow();
        if (row>=0 && table->item(row,0)) send("KILL "+table->item(row,0)->text());
    });
    connect(protect,&QCheckBox::toggled,this,[this](bool on){send(on?"PROTECT 1":"PROTECT 0");});
    connect(run,&QPushButton::clicked,this,[this]{add(script->toPlainText().simplified());});
    connect(random,&QPushButton::clicked,this,[this]{
        for (int i=0;i<10;++i) add(QString("BEGIN; UPDATE accounts SET bal = bal + 1 WHERE id = %1; COMMIT;").arg(1+i%4));
    });
}
void TxnPanel::reset() {
    states.clear(); attempts.clear(); ready->clear(); table->setRowCount(0);
    recovering.clear(); recoveryLog->clear();
    { QSignalBlocker block(protect); protect->setChecked(false); }
    kill->setEnabled(false);
    static_cast<Gantt *>(gantt)->clear(); average->setText("Average wait 0 ms");
}
void TxnPanel::selectTransaction(unsigned id) {
    for (int row=0;row<table->rowCount();++row)
        if (table->item(row,0) && table->item(row,0)->text().toUInt()==id) {
            table->selectRow(row); return;
        }
}
void TxnPanel::consume(const QStringList &e) {
    if (e.size()!=5) return;
    QString kind=e[1]; qulonglong id=e[2].toULongLong(), a=e[3].toULongLong(), b=e[4].toULongLong();
    if (e[0]=="M1" && kind=="RELEASE" && recovering.contains(id)) {
        recoveryLog->appendPlainText(QString("T%1 released table %2 row %3")
            .arg(id).arg(a>>32).arg(unsigned(a))); return;
    }
    if (e[0]=="M3" && kind=="ROLLBACK_ROW") {
        recoveryLog->appendPlainText(QString("T%1 rolled back table %2 row %3").arg(id).arg(a).arg(b)); return;
    }
    if (e[0]!="M2") return;
    if (kind=="PROGRESS") return;
    if (kind=="PROTECT") { QSignalBlocker block(protect); protect->setChecked(a!=0); return; }
    if (kind=="KILL") {
        recovering.insert(id); recoveryLog->appendPlainText(QString("T%1 kill requested").arg(id));
        states[id]="STOPPING"; refresh(); return;
    }
    if (kind=="COMMITTING") { states[id]="COMMITTING"; refresh(); return; }
    if (kind=="READY") { states[id]="READY"; attempts[id]=0; }
    else if (kind=="RUNNING") { states[id]="RUNNING"; attempts[id]=a; }
    else if (kind=="BLOCKED") states[id]="BLOCKED";
    else if (kind=="PREEMPT") states[id]="READY";
    else if (kind=="COMMIT") { states[id]="COMMITTED"; average->setText(QString("Average wait %1 ms").arg(b)); }
    else if (kind=="ABORT") states[id]="ABORTED";
    else if (kind=="RESTART") { states[id]="RESTARTED / READY"; attempts[id]=a; }
    else return;
    static_cast<Gantt *>(gantt)->event(id,kind); refresh();
}
void TxnPanel::refresh() {
    unsigned selected=table->currentRow()>=0 && table->item(table->currentRow(),0)
        ? table->item(table->currentRow(),0)->text().toUInt() : 0;
    ready->clear(); table->setRowCount(states.size()); int row=0;
    for (auto it=states.cbegin();it!=states.cend();++it,++row) {
        if (it.value().contains("READY")) ready->addItem(QString("T%1").arg(it.key()));
        table->setItem(row,0,new QTableWidgetItem(QString::number(it.key())));
        table->setItem(row,1,new QTableWidgetItem(it.value()));
        table->setItem(row,2,new QTableWidgetItem(QString::number(attempts.value(it.key()))));
    }
    if (selected) selectTransaction(selected);
}
