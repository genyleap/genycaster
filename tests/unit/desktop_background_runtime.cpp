// Actual Qt event-loop test. Linux/X11 with optional simulated tray owner.
// This does not claim Cocoa, Windows Explorer or Android device coverage.
#include "desktop_background.hpp"
#include "notification_badge_icon.hpp"
#include <QApplication>
#include <QIcon>
#include <QPixmap>
#include <QSystemTrayIcon>
#include <QTimer>
#include <QWindow>
#ifdef NDEBUG
#undef NDEBUG
#endif
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdio>
#include <cstring>
#ifdef GENYCASTER_TEST_X11
#include <X11/Xlib.h>
#endif

int main(int argc, char** argv)
{
    const bool tray = argc > 1 && std::strcmp(argv[1], "--tray") == 0;
#ifdef GENYCASTER_TEST_X11
    Display* display = nullptr;
    Window owner = 0;
    if (tray) {
        display = XOpenDisplay(nullptr);
        assert(display);
        owner = XCreateSimpleWindow(display, DefaultRootWindow(display),0,0,1,1,0,0,0);
        const auto selection = XInternAtom(display, "_NET_SYSTEM_TRAY_S0", False);
        XSetSelectionOwner(display, selection, owner, CurrentTime);
        XSync(display, False);
        assert(XGetSelectionOwner(display, selection) == owner);
    }
#else
    assert(!tray);
#endif
    int result = 0;
    {
        QApplication app(argc,argv);
        QPixmap pix(24,24); pix.fill(Qt::blue);
        app.setWindowIcon(QIcon(pix));
        QWindow window;
        window.resize(320,240);
        window.show();
        genycaster::ui::DesktopBackgroundController controller(app,window);
        assert(!QApplication::quitOnLastWindowClosed());
        window.hide();
        controller.showMainWindow();
        assert(window.isVisible());
        // A reopen arriving before the deferred close must cancel that close.
        assert(!window.close());
        controller.showMainWindow();
        QCoreApplication::processEvents();
        assert(window.isVisible());
        const auto base=app.windowIcon();
        assert(genycaster::ui::notificationBadgeIcon(base,0).cacheKey()==base.cacheKey());
        const auto marked=genycaster::ui::notificationBadgeIcon(base,12);
        assert(!marked.isNull()&&!marked.isMask());
        const auto image=marked.pixmap(48,48).toImage();
        int red=0;
        for(int y=0;y<image.height();++y)for(int x=0;x<image.width();++x){
            const auto c=image.pixelColor(x,y);
            if(c.red()>180&&c.green()<100&&c.blue()<130&&c.alpha()>200)++red;
        }
        assert(red>0);
        // A solid red badge has no opaque white perimeter. Render on a
        // transparent logo to isolate the badge from the icon's own pixels.
        QPixmap transparent(24,24);transparent.fill(Qt::transparent);
        const auto solid=genycaster::ui::notificationBadgeIcon(QIcon(transparent),1).pixmap(QSize(24,24),3.0).toImage();
        assert(solid.width()==72&&solid.height()==72);
        // Along the horizontal center of the top edge, the fill must be red,
        // never the previous white outline. Interior text is below this edge.
        const auto edge=solid.pixelColor(52,1);
        assert(edge.red()>180&&edge.green()<100&&edge.blue()<130&&edge.alpha()>180);
        controller.setUnreadCount(12);
        controller.setUnreadCount(0);
        controller.setExternalTray(true);
        controller.setExternalTray(false);
        assert(QSystemTrayIcon::isSystemTrayAvailable() == tray);
        int phase = 0;
        int ticks = 0;
        QTimer timer;
        QObject::connect(&timer,&QTimer::timeout,&app,[&]{
            ++ticks;
            if (phase == 0) {
                window.showMaximized();
                phase = 1;
                return;
            }
            if (phase == 1) {
                assert(window.visibility()==QWindow::Maximized);
                assert(!window.close());
                // Close must be deferred (not a native reentrancy).
                assert(window.visibility()==QWindow::Maximized);
                phase = 2;
                return;
            }
            if (phase == 2) {
                assert(window.visibility()==(tray?QWindow::Hidden:QWindow::Minimized));
                controller.showMainWindow();
                assert(window.visibility()==QWindow::Maximized);
                phase = 3;
                return;
            }
            if (phase == 3) {
                assert(!window.close());
                phase = 4;
                return;
            }
            if (phase == 4) {
                assert(window.visibility()==(tray?QWindow::Hidden:QWindow::Minimized));
                controller.showMainWindow();
                phase = 5;
                // Normal application quit, not an unconditional exit().
                QCoreApplication::quit();
            }
        });
        timer.start(80);
        QTimer::singleShot(5000,&app,[&]{std::fprintf(stderr,"quit watchdog\n");app.exit(9);});
        result = app.exec();
        assert(result==0 && phase==5 && ticks>=5);
        std::printf("PASS close/background/restore/maximized/explicit quit; tray=%d\n",tray);
    }
#ifdef GENYCASTER_TEST_X11
    if(display){XDestroyWindow(display,owner);XCloseDisplay(display);}
#endif
    return result;
}
