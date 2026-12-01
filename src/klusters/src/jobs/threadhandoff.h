// threadhandoff.h — the hand-offs between Klusters' threads, told to ThreadSanitizer.
//
// Klusters hands work and results between threads through Qt: a job goes to a QThreadPool, a
// result comes back as an event posted to the GUI thread, a worker's signal is queued.  Each of
// these orders the two threads (whatever the job wrote before posting is seen by the handler),
// but the order is made inside Qt's own mutexes, and a distribution's Qt is not built with
// ThreadSanitizer: TSan does not see it, and reports every job's inputs and every event's
// contents as a data race.  These functions state the order where Klusters makes it, so a TSan
// build reports only races that are real.
//
//   publish(p)  — on the sending thread, after the data handed over is written (TSan: release)
//   receive(p)  — on the receiving thread, before it is read (TSan: acquire)
//   post(r, e)  — publish(e), then QCoreApplication::postEvent(r, e)
//   removePosted(r, t) — QCoreApplication::removePostedEvents(r, t), after receiving every event
//                 posted so far: the events it deletes were never delivered
//   QueuedEmit  — held around an emit (or a queued invokeMethod) on a worker: Qt copies the
//                 arguments inside the emit, after anything published before it, so the emit holds
//                 a lock the delivery takes too
//   watchEventDelivery(app) — the GUI thread receives every posted event, and takes the queued
//                 calls' lock, as each is delivered
//
// In any other build they are empty inline functions and watchEventDelivery() does nothing.
#ifndef THREADHANDOFF_H
#define THREADHANDOFF_H

#include <QCoreApplication>
#include <QEvent>

#include <mutex>

#if defined(__SANITIZE_THREAD__)
#  define NS_THREAD_SANITIZER 1
#elif defined(__has_feature)
#  if __has_feature(thread_sanitizer)
#    define NS_THREAD_SANITIZER 1
#  endif
#endif

#ifdef NS_THREAD_SANITIZER
extern "C" void __tsan_acquire(void* addr);
extern "C" void __tsan_release(void* addr);
extern "C" void __tsan_ignore_thread_begin();
extern "C" void __tsan_ignore_thread_end();
#endif

namespace threadhandoff {

#ifdef NS_THREAD_SANITIZER
inline void publish(const void* p) { __tsan_release(const_cast<void*>(p)); }
inline void receive(const void* p) { __tsan_acquire(const_cast<void*>(p)); }
/** Held by QueuedEmit, and taken by the delivery filter before a queued call runs: the arguments
 *  are copied inside the emit, so no release before it covers them.  Recursive: a slot connected
 *  directly may emit again. */
inline std::recursive_mutex& queuedLock() { static std::recursive_mutex m; return m; }
/** The token every posted event also publishes, received by removePosted(): an event deleted
 *  undelivered is destroyed on the GUI thread without passing the delivery filter. */
inline const void* postedToken() { static const char token = 0; return &token; }
/** Held by post() and removePosted() in a TSan build only: an event posted between the receive and
 *  the removal would otherwise be deleted with nothing ordering its contents before (Qt's own lock
 *  orders them, unseen). */
inline std::mutex& postLock() { static std::mutex m; return m; }
#else
inline void publish(const void*) {}
inline void receive(const void*) {}
inline const void* postedToken() { return nullptr; }
#endif

/** Hold one around an emit whose queued connection carries it to another thread, or around a
 *  queued QMetaObject::invokeMethod.  Nothing in any other build. */
class QueuedEmit
{
public:
    QueuedEmit() = default;
    QueuedEmit(const QueuedEmit&) = delete;
    QueuedEmit& operator=(const QueuedEmit&) = delete;
#ifdef NS_THREAD_SANITIZER
private:
    std::lock_guard<std::recursive_mutex> lock{queuedLock()};
#endif
};

/** QCoreApplication::postEvent, with the event's contents published to its handler. */
inline void post(QObject* receiver, QEvent* event, int priority = Qt::NormalEventPriority)
{
#ifdef NS_THREAD_SANITIZER
    const std::lock_guard<std::mutex> lock(postLock());
#endif
    publish(event);
    publish(postedToken());
    QCoreApplication::postEvent(receiver, event, priority);
}

/** QCoreApplication::removePostedEvents, with the contents of the events it deletes received. */
inline void removePosted(QObject* receiver, int eventType = 0)
{
#ifdef NS_THREAD_SANITIZER
    const std::lock_guard<std::mutex> lock(postLock());
#endif
    receive(postedToken());
    QCoreApplication::removePostedEvents(receiver, eventType);
}

/** Installs, in a TSan build only, the application-wide filter that receives each event as it is
 *  delivered (see the preamble).  Call once, after the application object exists. */
void watchEventDelivery(QCoreApplication* app);

/** For its lifetime, TSan does not check this thread's memory accesses.  Only for writes whose
 *  readers accept, by a stated contract, a value seen in the middle of the update: the in-place
 *  .fet rows and times of Data::updateFeatureRow / updateTimestamp, read by superseded jobs whose
 *  result the generation guard then discards.  Anything else hidden this way is a race not looked at. */
class AcceptedTornWrites
{
public:
#ifdef NS_THREAD_SANITIZER
    AcceptedTornWrites() { __tsan_ignore_thread_begin(); }
    ~AcceptedTornWrites() { __tsan_ignore_thread_end(); }
#else
    AcceptedTornWrites() = default;
#endif
    AcceptedTornWrites(const AcceptedTornWrites&) = delete;
    AcceptedTornWrites& operator=(const AcceptedTornWrites&) = delete;
};

}

#endif // THREADHANDOFF_H
