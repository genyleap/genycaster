#include "push/desktop_session_bridge.hpp"
#include "push/desktop_session_state.hpp"
#include "push/desktop_session_receiver.hpp"
#include <QCoreApplication>
#include <QDateTime>
#include <QEventLoop>
#include <QTemporaryDir>
#include <QTimer>
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>

using genycaster::push::DesktopSessionBridge;
namespace session=genycaster::push::session;

int main(int argc,char** argv)
{
    QTemporaryDir runtime;
    assert(runtime.isValid());
    qputenv("XDG_RUNTIME_DIR",runtime.path().toUtf8());
    QCoreApplication app(argc,argv);
    const QUrl origin(QStringLiteral("https://example.test"));
    DesktopSessionBridge bridge(origin,{});
    const auto id=QStringLiteral("11111111-2222-4333-8444-555555555555");
    const auto other=QStringLiteral("22222222-3333-4444-8555-666666666666");
    const auto binding=QJsonObject{{QStringLiteral("id"),id},{QStringLiteral("origin"),origin.toString()},
        {QStringLiteral("capability"),QString(43,QChar('A'))}};
    assert(session::valid(binding));
    assert(session::write(QStringLiteral("binding"),binding));
    const auto now=QDateTime::currentMSecsSinceEpoch();
    const auto snapshot=[&](const QString& sub,int count,qint64 seen,qint64 observed){
        return QJsonObject{{QStringLiteral("subscriptionId"),sub},{QStringLiteral("count"),count},
            {QStringLiteral("seenAt"),seen},{QStringLiteral("observedAt"),observed}};
    };
    DesktopSessionBridge::publishBadge(0,0,false);
    assert(DesktopSessionBridge::unreadCount(7,0)==7); // presence is not a count
    int observed=-1;
    QEventLoop loop;
    DesktopSessionBridge::watchBadge(&app,[&]{
        observed=DesktopSessionBridge::unreadCount(0,0);
        if(observed==3)loop.quit();
    });
    QTimer::singleShot(0,&app,[&]{
        assert(session::write(QStringLiteral("receiver-badge"),snapshot(id,3,0,now)));
    });
    QTimer::singleShot(3000,&loop,&QEventLoop::quit);
    loop.exec();
    assert(observed==3); // GUI receives a filesystem event, no network refresh
    DesktopSessionBridge::publishBadge(0,0,false);
    assert(DesktopSessionBridge::unreadCount(0,0)==3); // no startup overwrite
    DesktopSessionBridge::publishReadWatermark(now);
    assert(DesktopSessionBridge::unreadCount(3,now)==0); // read wins
    assert(session::write(QStringLiteral("receiver-badge"),snapshot(id,8,0,now+10)));
    assert(DesktopSessionBridge::unreadCount(0,now)==0); // stale server watermark
    assert(session::write(QStringLiteral("receiver-badge"),snapshot(other,9,now,now+20)));
    assert(DesktopSessionBridge::unreadCount(0,now)==0); // cross-account receipt rejected
    assert(session::write(QStringLiteral("receiver-badge"),snapshot(id,2,now,now+600000)));
    assert(DesktopSessionBridge::unreadCount(0,now)==0); // invalid future receipt
    assert(session::write(QStringLiteral("receiver-badge"),snapshot(id,2,now,now+1000)));
    assert(DesktopSessionBridge::unreadCount(0,now)==2);
    DesktopSessionBridge::publishReadWatermark(now);
    assert(DesktopSessionBridge::unreadCount(0,now)==2); // repeat read cannot erase newer count
    DesktopSessionBridge::suspendReceiver();
    assert(session::read(QStringLiteral("suspended")).value(QStringLiteral("subscriptionId")).toString()==id);
    assert(!DesktopSessionBridge::ensureReceiver());
    assert(DesktopSessionBridge::binding()==id);
    DesktopSessionBridge::clear();
    assert(session::read(QStringLiteral("suspended")).isEmpty());
    assert(DesktopSessionBridge::unreadCount(0,0)==0);
    assert(session::read(QStringLiteral("receiver-badge")).isEmpty());
    // An invalid session retires the receiver, not the application event loop.
    auto receiver=genycaster::push::createDesktopSessionReceiver({},{});
    QEventLoop stillRunning;
    bool heartbeat=false;
    QTimer::singleShot(20,&stillRunning,[&]{heartbeat=true;stillRunning.quit();});
    stillRunning.exec();
    assert(heartbeat);
    assert(!receiver->active());
    receiver->stop();
}

