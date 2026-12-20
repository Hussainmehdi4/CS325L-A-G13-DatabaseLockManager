/* Owner: Muhammad Ehtisham. Transactions panel. */
#pragma once
#include <QtWidgets>
#include <functional>
class TxnPanel : public QWidget {
public:
    TxnPanel(std::function<void(const QString &)> control,
             std::function<unsigned(const QString &)> submit, QWidget *parent=nullptr);
    void consume(const QStringList &event);
    void reset();
    void selectTransaction(unsigned id);
private:
    std::function<void(const QString &)> send;
    std::function<unsigned(const QString &)> add;
    QTableWidget *table;
    QListWidget *ready;
    QWidget *gantt;
    QPlainTextEdit *script;
    QComboBox *policy, *templates;
    QSpinBox *quantum;
    QPushButton *kill;
    QCheckBox *protect;
    QPlainTextEdit *recoveryLog;
    QSet<qulonglong> recovering;
    QLabel *average;
    QMap<qulonglong, QString> states;
    QMap<qulonglong, qulonglong> attempts;
    void refresh();
};
