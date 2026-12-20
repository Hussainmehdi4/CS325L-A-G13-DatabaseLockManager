/* Owner: Nouman Akhtar. SQL entry, results and buffer-pool map. */
#include "query_panel.h"
#include "../include/query_trace.h"
#include <utility>
QueryPanel::QueryPanel(std::function<void(const QString &)> control,
                       std::function<unsigned(const QString &)> submit, QWidget *parent)
    : QWidget(parent), send(std::move(control)), add(std::move(submit)) {
    auto *layout=new QVBoxLayout(this);
    auto *bar=new QHBoxLayout;
    history=new QComboBox(this); history->setMinimumWidth(200);
    auto *runButton=new QPushButton("Run",this), *trace=new QPushButton("Run trace",this);
    bar->addWidget(new QLabel("History",this)); bar->addWidget(history,1);
    bar->addWidget(runButton); bar->addWidget(trace); layout->addLayout(bar);
    input=new QPlainTextEdit(this); input->setMaximumHeight(100);
    input->setPlainText("SELECT * FROM accounts WHERE id = 1;"); layout->addWidget(input);
    connect(runButton,&QPushButton::clicked,this,[this]{run();});
    connect(trace,&QPushButton::clicked,this,[this]{runTrace();});
    connect(history,&QComboBox::textActivated,this,[this](const QString &v){input->setPlainText(v);});
    auto *split=new QSplitter(Qt::Vertical,this); layout->addWidget(split,1);
    results=new QTableWidget(0,2,split); results->setHorizontalHeaderLabels({"ID","Value"});
    results->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    results->setEditTriggers(QAbstractItemView::NoEditTriggers);
    auto *pool=new QWidget(split); auto *pl=new QVBoxLayout(pool); auto *controls=new QHBoxLayout;
    policy=new QComboBox(pool); policy->addItems({"FIFO","LRU"}); policy->setCurrentText("LRU");
    size=new QSpinBox(pool); size->setRange(1,32); size->setValue(4);
    stats=new QLabel(pool);
    controls->addWidget(new QLabel("Replacement",pool)); controls->addWidget(policy);
    controls->addWidget(new QLabel("Frames",pool)); controls->addWidget(size); controls->addWidget(stats,1);
    pl->addLayout(controls);
    frames=new QTableWidget(1,4,pool); frames->horizontalHeader()->hide(); frames->verticalHeader()->hide();
    frames->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    frames->verticalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    frames->setEditTriggers(QAbstractItemView::NoEditTriggers); pl->addWidget(frames);
    auto *legend=new QHBoxLayout;
    for (auto entry : {qMakePair("Hit","#a9dfbf"),qMakePair("Miss","#f7d58b"),
                       qMakePair("Evicted","#eaa2a2"),qMakePair("Empty","#e8edf1")}) {
        auto *label=new QLabel(entry.first,pool);
        label->setStyleSheet(QString("background:%1;color:#202020;padding:3px 9px").arg(entry.second));
        legend->addWidget(label);
    }
    legend->addStretch(); pl->addLayout(legend);
    split->addWidget(results); split->addWidget(pool); split->setStretchFactor(0,1); split->setStretchFactor(1,1);
    connect(policy,&QComboBox::currentTextChanged,this,[this](const QString &v){send("MODE "+v.toLower());});
    connect(size,&QSpinBox::valueChanged,this,[this](int v){send("SIZE "+QString::number(v));});
    reset();
}
void QueryPanel::reset() {
    hits=misses=current=0; tracePending=false; frameText.clear(); framePage.clear(); pageColor.clear(); results->setRowCount(0);
    redraw();
}
void QueryPanel::run() {
    QString sql=input->toPlainText().trimmed();
    if (sql.isEmpty()) return;
    if (!sql.startsWith("BEGIN",Qt::CaseInsensitive)) {
        if (sql.endsWith(';')) sql.chop(1);
        sql="BEGIN; "+sql+"; COMMIT;";
    }
    results->setRowCount(0); current=add(sql.simplified());
    if (history->findText(input->toPlainText())<0) history->insertItem(0,input->toPlainText());
}
unsigned QueryPanel::runTrace(bool reset) {
    if (reset) {
        // VIVA: wait for the daemon's reset acknowledgement before submitting.
        tracePending=true; send("SIZE "+QString::number(size->value())); return 0;
    }
    QString script="BEGIN; ";
    for (unsigned page:dblm_query_trace)
        script+=QString("SELECT * FROM accounts WHERE id = %1; ").arg(page*4+1);
    script+="COMMIT;";
    input->setPlainText(script); results->setRowCount(0); current=add(script);
    return unsigned(current);
}
void QueryPanel::rows(qulonglong txn, const QString &text) {
    if (txn!=current) return;
    const auto lines=text.split('|',Qt::SkipEmptyParts);
    results->setRowCount(lines.size());
    for (int i=0;i<lines.size();++i) {
        int comma=lines[i].indexOf(',');
        results->setItem(i,0,new QTableWidgetItem(comma<0?lines[i]:lines[i].left(comma)));
        results->setItem(i,1,new QTableWidgetItem(comma<0?"":lines[i].mid(comma+1)));
    }
}
void QueryPanel::consume(const QStringList &e) {
    if (e.size()!=5 || e[0]!="M3") return;
    QString kind=e[1]; qulonglong a=e[3].toULongLong(), b=e[4].toULongLong();
    if (kind=="HIT" || kind=="MISS") {
        if (kind=="HIT") ++hits; else ++misses;
        pageColor[unsigned(a)]=kind=="HIT"?QColor("#a9dfbf"):QColor("#f7d58b");
    } else if (kind=="COUNTS") { hits=a; misses=b; }
    else if (kind=="EVICT") {
        // VIVA: highlight the frame receiving the replacement page in red.
        pageColor[unsigned(a)]=QColor("#eaa2a2");
    }
    else if (kind=="FRAME") {
        unsigned page=unsigned(b>>32), pins=unsigned((b & 0xffffffffu)>>1);
        framePage[unsigned(a)]=page;
        frameText[unsigned(a)]=QString("F%1  P%2\n%3  pins %4").arg(a).arg(page).arg((b&1)?"dirty":"clean").arg(pins);
        // VIVA: the frame event carries the page ID and pin/dirty flags.
    } else if (kind=="POOL" || kind=="POOL_RESET") {
        if (kind=="POOL_RESET") {
            hits=misses=0; frameText.clear(); framePage.clear(); pageColor.clear();
            if (tracePending) { tracePending=false; runTrace(false); }
        }
        QSignalBlocker s(size), p(policy);
        size->setValue(int(a)); policy->setCurrentText(b==0?"FIFO":"LRU");
    } else return;
    // VIVA: coalesce frequent frame updates so input remains responsive.
    if (!redrawPending) {
        redrawPending=true;
        QTimer::singleShot(100,this,[this]{redrawPending=false; redraw();});
    }
}
void QueryPanel::redraw() {
    int n=size->value(); frames->setRowCount((n+3)/4);
    for (int i=0;i<((n+3)/4)*4;++i) {
        auto *item=new QTableWidgetItem(i<n?frameText.value(i,QString("F%1  empty").arg(i)):"");
        item->setTextAlignment(Qt::AlignCenter);
        item->setBackground(framePage.contains(i) ? pageColor.value(framePage.value(i),QColor("#dce6ef")) :
                            QColor("#e8edf1")); frames->setItem(i/4,i%4,item);
    }
    double ratio=(hits+misses)?100.0*hits/(hits+misses):0;
    stats->setText(QString("Hits %1   Misses %2   Hit ratio %3%").arg(hits).arg(misses).arg(ratio,0,'f',1));
}
