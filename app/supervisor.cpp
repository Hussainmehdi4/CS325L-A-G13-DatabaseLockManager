/* Owner: shared. Process supervision with nonblocking pipes and waitpid. */
#include "supervisor.h"
#include <QApplication>
#include <QDateTime>
#include <QDir>
#include <QVector>
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>
extern char **environ;
namespace {
bool makePipe(int p[2]) {
    if (pipe(p)<0) return false;
    for (int fd:{p[0],p[1]}) {
        if (fcntl(fd,F_SETFD,FD_CLOEXEC)<0) { close(p[0]); close(p[1]); return false; }
    }
    return true;
}
void nonblock(int fd) { int f=fcntl(fd,F_GETFL); if (f>=0) fcntl(fd,F_SETFL,f|O_NONBLOCK); }
}
Supervisor::Supervisor(QObject *parent) : QObject(parent) {
    timer.setInterval(100);
    connect(&timer,&QTimer::timeout,this,[this]{tick();}); timer.start();
}
void Supervisor::startAll() {
    if (starting || stopping || allReady) return;
    for (const auto &c:children) if (c.pid>0) return;
    starting=true; launch(0);
}
void Supervisor::launch(int i) {
    int in[2], out[2], ev[2];
    if (!makePipe(in)) { log("Cannot create control pipe"); starting=false; stopAll(); return; }
    if (!makePipe(out)) { close(in[0]); close(in[1]); log("Cannot create log pipe"); starting=false; stopAll(); return; }
    if (!makePipe(ev)) { close(in[0]); close(in[1]); close(out[0]); close(out[1]); log("Cannot create event pipe"); starting=false; stopAll(); return; }
    nonblock(in[1]); nonblock(out[0]); nonblock(ev[0]); nonblock(ev[1]);
    QByteArray path=QDir(QApplication::applicationDirPath()).filePath(names[i]).toLocal8Bit();
    QVector<QByteArray> env;
    for (char **p=environ;*p;++p) if (!QByteArray(*p).startsWith("DBLM_EVENT_FD=")) env.append(*p);
    env.append("DBLM_EVENT_FD=198");
    QVector<char *> envp; for (auto &s:env) envp.append(s.data()); envp.append(nullptr);
    char *args[]={path.data(),nullptr};
    pid_t pid=fork();
    if (pid==0) {
        // VIVA: prepare the environment before fork and only use POSIX calls in the child.
        if (dup2(in[0],STDIN_FILENO)<0 || dup2(out[1],STDOUT_FILENO)<0 ||
            dup2(out[1],STDERR_FILENO)<0 || dup2(ev[1],198)<0) _exit(126);
        close(in[0]); close(in[1]); close(out[0]); close(out[1]); close(ev[0]); close(ev[1]);
        execve(path.constData(),args,envp.data()); _exit(127);
    }
    close(in[0]); close(out[1]); close(ev[1]);
    if (pid<0) { close(in[1]); close(out[0]); close(ev[0]); log("Cannot fork "+names[i]); starting=false; stopAll(); return; }
    auto &c=children[i]; c.pid=pid; c.input=in[1]; c.output=out[0]; c.events=ev[0];
    c.outNote=new QSocketNotifier(c.output,QSocketNotifier::Read,this);
    c.eventNote=new QSocketNotifier(c.events,QSocketNotifier::Read,this);
    c.writeNote=new QSocketNotifier(c.input,QSocketNotifier::Write,this); c.writeNote->setEnabled(false);
    connect(c.outNote,&QSocketNotifier::activated,this,[this,i]{drain(i,false);});
    connect(c.eventNote,&QSocketNotifier::activated,this,[this,i]{drain(i,true);});
    connect(c.writeNote,&QSocketNotifier::activated,this,[this,i]{flush(i);});
    log("Starting "+names[i]);
}
void Supervisor::drain(int i, bool events) {
    auto &c=children[i]; int fd=events?c.events:c.output;
    if (fd<0) return;
    auto &buf=events?c.eventBuf:c.outBuf;
    char data[8192];
    for (int reads=0;reads<8;++reads) {
        ssize_t n=read(fd,data,sizeof(data));
        if (n>0) buf.append(data,n);
        else {
            if (n==0) { auto *note=events?c.eventNote:c.outNote; if (note) note->setEnabled(false); }
            if (n<0 && errno==EINTR) continue;
            break;
        }
    }
    int newline;
    while ((newline=buf.indexOf('\n'))>=0) {
        QString line=QString::fromUtf8(buf.left(newline)); buf.remove(0,newline+1);
        if (events) {
            auto fields=line.split(' ',Qt::SkipEmptyParts);
            if (fields.size()==5 && event) event(fields);
        } else {
            if (log && !line.isEmpty()) log(names[i]+": "+line);
            if (this->line) this->line(i,line);
            if (line==names[i]+" ready" && !c.up && !stopping) {
                c.up=true; if (status) status(i,true);
                // VIVA: wait for the previous daemon's ready line before starting the next.
                if (starting && i<2) launch(i+1);
                else if (starting) { starting=false; allReady=true; if (ready) ready(); }
            }
        }
    }
}
bool Supervisor::command(int i,const QString &line) {
    if (i<0 || i>=3 || children[i].input<0 || stopping) return false;
    auto &c=children[i]; QByteArray bytes=line.toUtf8();
    if (bytes.size()>2200 || c.pending.size()+bytes.size()>65536) return false;
    c.pending.append(bytes); c.pending.append('\n'); flush(i); return true;
}
void Supervisor::flush(int i) {
    auto &c=children[i];
    while (!c.pending.isEmpty() && c.input>=0) {
        ssize_t n=write(c.input,c.pending.constData(),size_t(c.pending.size()));
        if (n>0) c.pending.remove(0,n);
        else if (n<0 && errno==EINTR) continue;
        else { if (n<0 && errno!=EAGAIN && errno!=EWOULDBLOCK) c.pending.clear(); break; }
    }
    if (c.writeNote) c.writeNote->setEnabled(!c.pending.isEmpty());
}
void Supervisor::stopAll() {
    if (stopping) return;
    starting=false; allReady=false; stopping=true; stopDeadline=QDateTime::currentMSecsSinceEpoch()+8000;
    for (auto it=children.rbegin();it!=children.rend();++it) if (it->pid>0) kill(it->pid,SIGINT);
    tick();
}
void Supervisor::closeChild(int i) {
    auto &c=children[i];
    drain(i,false); drain(i,true);
    for (auto *n:{c.outNote,c.eventNote,c.writeNote}) if (n) { n->setEnabled(false); n->deleteLater(); }
    for (int fd:{c.output,c.events,c.input}) if (fd>=0) close(fd);
    c=Child{}; if (status) status(i,false);
}
void Supervisor::tick() {
    for (int i=0;i<3;++i) {
        auto &c=children[i]; if (c.pid<=0) continue;
        int result; pid_t p=waitpid(c.pid,&result,WNOHANG);
        if (p==c.pid) {
            bool unexpected=!stopping;
            if (unexpected) starting=false;
            closeChild(i); if (log) log(names[i]+" stopped");
            if (unexpected) { if (log) log("A daemon exited unexpectedly"); stopAll(); return; }
        } else if (stopping && QDateTime::currentMSecsSinceEpoch()>stopDeadline) kill(c.pid,SIGKILL);
    }
    if (stopping) {
        for (const auto &c:children) if (c.pid>0) return;
        stopping=false; if (stopped) stopped();
    }
}
