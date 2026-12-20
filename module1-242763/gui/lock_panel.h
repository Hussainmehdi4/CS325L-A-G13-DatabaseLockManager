/* Owner: Hussain Mehdi. Lock Table panel. */
#pragma once
#include <QtWidgets>
#include <QTextBlock>
#include <functional>
class LockPanel : public QWidget {
public:
    explicit LockPanel(std::function<void(const QString &)> control, QWidget *parent = nullptr);
    void consume(const QStringList &event);
    void reset();
private:
    std::function<void(const QString &)> send;
    QTableWidget *table;
    QWidget *graph;
    QPlainTextEdit *log;
    QLabel *counts;
    QRadioButton *detect, *waitdie;
    QMap<qulonglong, QStringList> held, waiting;
    QHash<QString,QTextBlock> grantBlocks;
    QHash<QString,int> grantCounts;
    QHash<QString,qulonglong> grantModes;
    QVector<QPair<qulonglong, qulonglong>> edges;
    qulonglong victim = 0;
    int grants = 0, waits = 0, aborts = 0, deadlocks = 0;
    void render();
};
