/* Owner: Nouman Akhtar. Query Console panel. */
#pragma once
#include <QtWidgets>
#include <functional>
class QueryPanel : public QWidget {
public:
    QueryPanel(std::function<void(const QString &)> control,
               std::function<unsigned(const QString &)> submit, QWidget *parent=nullptr);
    void consume(const QStringList &event);
    void rows(qulonglong txn, const QString &text);
    unsigned runTrace(bool reset=true);
    QPair<qulonglong,qulonglong> counters() const { return {hits,misses}; }
    void reset();
private:
    std::function<void(const QString &)> send;
    std::function<unsigned(const QString &)> add;
    QPlainTextEdit *input;
    QComboBox *history, *policy;
    QSpinBox *size;
    QTableWidget *results, *frames;
    QLabel *stats;
    QMap<unsigned, QString> frameText;
    QMap<unsigned, unsigned> framePage;
    QMap<unsigned, QColor> pageColor;
    qulonglong hits=0, misses=0, current=0;
    bool redrawPending=false;
    bool tracePending=false;
    void run();
    void redraw();
};
