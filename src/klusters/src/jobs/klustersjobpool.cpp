// klustersjobpool.cpp — see klustersjobpool.h for the design rationale.
#include "klustersjobpool.h"
#include "threadhandoff.h"

#include <QThread>
#include <QThreadPool>

namespace {
// The pools' hand-offs, told to ThreadSanitizer (threadhandoff.h).  In a TSan build a job runs
// inside a shim: the job's inputs, written before start(), are received when it runs, and its
// work is published to drain().  In any other build the job goes to the pool as it is.
#ifdef NS_THREAD_SANITIZER
const char drainToken = 0;

class HandoffShim : public QRunnable {
public:
    explicit HandoffShim(QRunnable* j) : job(j) { setAutoDelete(true); }
    void run() override {
        threadhandoff::receive(this);   // the job and this shim, written before start()
        const bool own = job->autoDelete();
        job->run();
        threadhandoff::publish(&drainToken);
        if (own) delete job;
    }
private:
    QRunnable* job;
};

QRunnable* handedOff(QRunnable* job)
{
    auto* shim = new HandoffShim(job);
    threadhandoff::publish(shim);
    return shim;
}
#else
QRunnable* handedOff(QRunnable* job) { return job; }
#endif
}

QThreadPool* KlustersJobPool::pool()
{
    static QThreadPool* p = []{
        auto* pool = new QThreadPool;
        // idealThreadCount keeps every core busy; the floor keeps small
        // machines from serialising all loaders behind one or two workers.
        // Note jobs that sleep-poll a Data status (waiting out a concurrent
        // computation of the same cluster) occupy a worker while they wait,
        // which the floor also cushions.
        pool->setMaxThreadCount(qMax(4, QThread::idealThreadCount()));
        return pool;
    }();
    return p;
}

QThreadPool* KlustersJobPool::interactivePool()
{
    static QThreadPool* p = []{
        auto* pool = new QThreadPool;
        // Full-size, deliberately: alone, the interactive lane fills waveform
        // and correlogram panes on every core exactly as the single pool did;
        // only an overlap with running batch computes oversubscribes, and
        // there the OS timeslicing IS the design — batch yields for the
        // seconds the burst lasts (see the header preamble).
        pool->setMaxThreadCount(qMax(4, QThread::idealThreadCount()));
        return pool;
    }();
    return p;
}

void KlustersJobPool::start(QRunnable* job, Priority priority)
{
    if (priority == InteractivePriority)
        interactivePool()->start(handedOff(job));
    else
        pool()->start(handedOff(job), priority);
}

void KlustersJobPool::drain()
{
    // One pass per lane retires everything: every enqueue happens on the GUI
    // thread, so no draining job can put a new job on either lane.
    pool()->waitForDone();
    interactivePool()->waitForDone();
#ifdef NS_THREAD_SANITIZER
    threadhandoff::receive(&drainToken);
#endif
}

// ── threadhandoff::watchEventDelivery (declared in threadhandoff.h) ──
#ifdef NS_THREAD_SANITIZER
namespace {
class DeliveryWatch : public QObject {
public:
    using QObject::QObject;
    bool eventFilter(QObject*, QEvent* e) override {
        if (e->type() == QEvent::MetaCall) {
            // Waits for an emit still copying its arguments (QueuedEmit), which orders them.
            const std::lock_guard<std::recursive_mutex> lock(threadhandoff::queuedLock());
        } else if (e->type() >= QEvent::User) {
            threadhandoff::receive(e);
        }
        return false;
    }
};
}
void threadhandoff::watchEventDelivery(QCoreApplication* app)
{
    app->installEventFilter(new DeliveryWatch(app));
}
#else
void threadhandoff::watchEventDelivery(QCoreApplication*) {}
#endif
