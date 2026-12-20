/* Owner: Hussain Mehdi. Lock Table view and wait-for graph. */
#include "lock_panel.h"
#include <cmath>
#include <utility>
namespace {
QString resource(qulonglong rid) {
    const QStringList names = {"?", "accounts", "employees", "inventory"};
    unsigned table = unsigned(rid >> 32), key = unsigned(rid);
    QString name = table < unsigned(names.size()) ? names[int(table)] : QString::number(table);
    return key == UINT32_MAX ? name + " / table" : name + " / " + QString::number(key);
}
class WaitGraph : public QWidget {
public:
    QVector<QPair<qulonglong, qulonglong>> edges;
    qulonglong victim = 0;
    explicit WaitGraph(QWidget *p) : QWidget(p) { setMinimumHeight(170); }
protected:
    void paintEvent(QPaintEvent *) override {
        QPainter p(this); p.setRenderHint(QPainter::Antialiasing);
        p.fillRect(rect(), palette().base());
        QSet<qulonglong> ids;
        for (auto e : edges) { ids.insert(e.first); ids.insert(e.second); }
        if (victim) ids.insert(victim);
        if (ids.isEmpty()) { p.drawText(rect(), Qt::AlignCenter, "No waiting transactions"); return; }
        auto list = ids.values(); std::sort(list.begin(), list.end());
        QMap<qulonglong, QPointF> pos;
        QPointF center(width()/2.0, height()/2.0);
        double radius = qMax(20.0, qMin(width(), height())/2.0 - 26);
        for (int i = 0; i < list.size(); ++i) {
            double angle = 6.28318530718 * i / list.size() - 1.57079632679;
            pos[list[i]] = center + QPointF(radius*std::cos(angle), radius*std::sin(angle));
        }
        p.setPen(QPen(QColor("#bd7c18"), 2));
        // VIVA: arrow direction goes from the waiting transaction to its blocker.
        for (auto e : edges) {
            QPointF a = pos[e.first], b = pos[e.second], d = b-a;
            double len = std::hypot(d.x(), d.y()); if (len < 1) continue;
            QPointF u = d/len, tip = b-u*19, side(-u.y(), u.x());
            p.drawLine(a+u*19, tip);
            QPolygonF arrow; arrow << tip << tip-u*9+side*4 << tip-u*9-side*4;
            p.setBrush(QColor("#bd7c18")); p.drawPolygon(arrow);
        }
        for (auto id : list) {
            p.setBrush(id == victim ? QColor("#d64b4b") : QColor("#3979ad"));
            p.setPen(Qt::NoPen); p.drawEllipse(pos[id], 19, 19);
            p.setPen(Qt::white); p.drawText(QRectF(pos[id].x()-19,pos[id].y()-19,38,38),
                Qt::AlignCenter, QString::number(id));
        }
    }
};
}
LockPanel::LockPanel(std::function<void(const QString &)> control, QWidget *parent)
    : QWidget(parent), send(std::move(control)) {
    auto *layout = new QVBoxLayout(this);
    auto *modes = new QHBoxLayout;
    detect = new QRadioButton("Deadlock Detection", this);
    waitdie = new QRadioButton("Wait-Die", this); detect->setChecked(true);
    modes->addWidget(detect); modes->addWidget(waitdie); modes->addStretch(); layout->addLayout(modes);
    connect(detect, &QRadioButton::clicked, this, [this]{ send("MODE detect"); });
    connect(waitdie, &QRadioButton::clicked, this, [this]{ send("MODE waitdie"); });
    counts = new QLabel(this); layout->addWidget(counts);
    auto *split = new QSplitter(Qt::Vertical, this);
    table = new QTableWidget(0, 3, split);
    table->setHorizontalHeaderLabels({"Resource", "Holders", "Waiters"});
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    graph = new WaitGraph(split);
    log = new QPlainTextEdit(split); log->setReadOnly(true); log->setMaximumBlockCount(500);
    split->addWidget(table); split->addWidget(graph); split->addWidget(log);
    split->setStretchFactor(0, 2); split->setStretchFactor(1, 2); split->setStretchFactor(2, 1);
    layout->addWidget(split); reset();
}
void LockPanel::reset() {
    grants=waits=aborts=deadlocks=0; victim=0; held.clear(); waiting.clear(); edges.clear();
    log->clear(); grantBlocks.clear(); grantCounts.clear(); grantModes.clear(); detect->setChecked(true); render();
}
void LockPanel::consume(const QStringList &e) {
    if (e.size()!=5 || e[0]!="M1") return;
    QString kind=e[1]; qulonglong id=e[2].toULongLong(), a=e[3].toULongLong(), b=e[4].toULongLong();
    if (kind=="SNAP_BEGIN") { held.clear(); waiting.clear(); edges.clear(); return; }
    if (kind=="HELD" || kind=="QUEUED") {
        QString label=QString("T%1 %2").arg(id).arg(b==1?"S":"X");
        (kind=="HELD" ? held : waiting)[a].append(label); return;
    }
    if (kind=="EDGE") { edges.append({id,a}); return; }
    if (kind=="SNAP_END") { render(); return; }
    QString grantKey=QString("%1/%2").arg(id).arg(a);
    if (kind=="REENTER") {
        // VIVA: update the original line even when other events followed it.
        QTextBlock block=grantBlocks.value(grantKey);
        if (block.isValid()) {
            int count=++grantCounts[grantKey];
            QTextCursor cursor(block); cursor.select(QTextCursor::BlockUnderCursor);
            cursor.insertText(QString("GRANT  T%1  %2  %3  x%4").arg(id).arg(resource(a))
                              .arg(grantModes.value(grantKey)).arg(count));
        }
        return;
    }
    if (kind=="CLEANUP") {
        log->appendPlainText(QString("CLEANUP  T%1  %2 locks released").arg(id).arg(a)); return;
    }
    if (kind=="GRANT") ++grants;
    else if (kind=="WAIT") ++waits;
    else if (kind=="ABORT") ++aborts;
    else if (kind=="DEADLOCK") { ++deadlocks; victim=id; }
    else if (kind!="RELEASE") return;
    log->appendPlainText(QString("%1  T%2  %3  %4").arg(kind).arg(id).arg(resource(a)).arg(b));
    if (kind=="GRANT") {
        grantBlocks[grantKey]=log->document()->lastBlock(); grantCounts[grantKey]=1; grantModes[grantKey]=b;
    } else if (kind=="RELEASE") {
        grantBlocks.remove(grantKey); grantCounts.remove(grantKey); grantModes.remove(grantKey);
    }
    counts->setText(QString("Grants %1   Waits %2   Aborts %3   Deadlocks %4")
                    .arg(grants).arg(waits).arg(aborts).arg(deadlocks));
}
void LockPanel::render() {
    QSet<qulonglong> keys;
    for (auto it=held.cbegin(); it!=held.cend(); ++it) keys.insert(it.key());
    for (auto it=waiting.cbegin(); it!=waiting.cend(); ++it) keys.insert(it.key());
    auto list=keys.values(); std::sort(list.begin(),list.end()); table->setRowCount(list.size());
    for (int i=0;i<list.size();++i) {
        auto rid=list[i];
        auto *name=new QTableWidgetItem(resource(rid)); table->setItem(i,0,name);
        auto *h=new QTableWidgetItem(held.value(rid).join(", ")); h->setBackground(QColor("#a9dfbf")); table->setItem(i,1,h);
        auto *w=new QTableWidgetItem(waiting.value(rid).join(", ")); w->setBackground(QColor("#f7d58b")); table->setItem(i,2,w);
    }
    auto *g=static_cast<WaitGraph *>(graph); g->edges=edges; g->victim=victim; g->update();
    counts->setText(QString("Grants %1   Waits %2   Aborts %3   Deadlocks %4")
                    .arg(grants).arg(waits).arg(aborts).arg(deadlocks));
}
