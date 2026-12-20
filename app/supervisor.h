/* Owner: shared. Nonblocking daemon supervisor for the Qt window. */
#pragma once
#include <QObject>
#include <QSocketNotifier>
#include <QTimer>
#include <array>
#include <functional>
#include <sys/types.h>
class Supervisor : public QObject {
public:
    explicit Supervisor(QObject *parent=nullptr);
    std::function<void(const QStringList &)> event;
    std::function<void(int,const QString &)> line;
    std::function<void(const QString &)> log;
    std::function<void(int,bool)> status;
    std::function<void()> ready, stopped;
    void startAll();
    void stopAll();
    bool command(int module, const QString &line);
    bool running() const { return allReady && !stopping; }
private:
    struct Child {
        pid_t pid=-1;
        int output=-1, events=-1, input=-1;
        QSocketNotifier *outNote=nullptr, *eventNote=nullptr, *writeNote=nullptr;
        QByteArray outBuf, eventBuf, pending;
        bool up=false;
    };
    std::array<Child,3> children;
    QStringList names={"lockd","schedd","queryd"};
    QTimer timer;
    bool starting=false, stopping=false, allReady=false;
    qint64 stopDeadline=0;
    void launch(int index);
    void drain(int index, bool events);
    void flush(int index);
    void tick();
    void closeChild(int index);
};
