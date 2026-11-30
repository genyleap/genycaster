module;

#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QEvent>
#include <QObject>
#include <QPointer>
#include <QList>
#include <QSet>
#include <QLoggingCategory>
#include <QMetaProperty>
#include <QMetaMethod>
#include <QString>
#include <QVariant>
#include <QQmlApplicationEngine>
#include <QQmlIncubationController>
#include <QQmlProperty>
#include <QtQml/qqml.h>
#include <QQuickItem>
#include <QQuickWindow>

module genycaster.ui.bootstrap.teardown;

namespace genycaster::ui::bootstrap {
namespace {
Q_LOGGING_CATEGORY(qmlTeardownLog, "genycaster.qml.teardown", QtWarningMsg)

[[nodiscard]] QList<QPointer<QObject>> guardedRoots(const QQmlApplicationEngine& engine)
{
    QList<QPointer<QObject>> roots;
    for (QObject* const root : engine.rootObjects())
        roots.append(QPointer<QObject>{root});
    return roots;
}
} // namespace

void releaseQmlRoots(QQmlApplicationEngine& engine, QQuickWindow* mainWindow)
{
    // The window normally advances incubators on frame/timer callbacks. At
    // shutdown finish already admitted delegates while their QML contexts are live,
    // then disable further deferred creation before destroying their owners.
    // The last QQuickWindow can already have detached its controller during
    // close. Pending incubators belong to the engine, not the controller.
    // Attach a local, manually driven controller even in that case; never
    // depend on a window or timer after the application event loop stops.
    QQmlIncubationController finalController;
    engine.setIncubationController(&finalController);
    if (auto* const controller = engine.incubationController()) {
        const auto initialCount = controller->incubatingObjectCount();
        const QDeadlineTimer deadline{500};
        qCDebug(qmlTeardownLog) << "beforeDrain" << initialCount
                              << "roots" << engine.rootObjects().size();
        while (controller->incubatingObjectCount() > 0 && !deadline.hasExpired())
            controller->incubateFor(10);
        const auto afterDrain = controller->incubatingObjectCount();
        qCDebug(qmlTeardownLog) << "afterDrain" << afterDrain;
        // Loading a component URL is distinct from incubating its object.
        // Inspect Loading loaders even when the public incubation count is
        // zero. Cancel only unfinished work, while contexts still exist.
        QList<QPointer<QObject>> pending;
        // QObject ownership and visual parenting can differ (Popup,
        // Loader and reparented Item trees). Inspect both without changing
        // their parentage, and visit each object only once.
        QList<QPointer<QObject>> scan = guardedRoots(engine);
        QSet<QObject*> visited;
        while (!scan.isEmpty()) {
            const auto guard = scan.takeLast();
            QObject* const object = guard.data();
            if (!object || visited.contains(object))
                continue;
            visited.insert(object);
            for (QObject* const child : object->children())
                scan.append(QPointer<QObject>{child});
            if (auto* const item = qobject_cast<QQuickItem*>(object)) {
                for (QQuickItem* const child : item->childItems())
                    scan.append(QPointer<QObject>{child});
            } else if (auto* const window = qobject_cast<QQuickWindow*>(object)) {
                if (window->contentItem())
                    scan.append(QPointer<QObject>{window->contentItem()});
            }
            if (qmlEngine(object) != &engine || !object->inherits("QQuickLoader")
                || !object->property("active").toBool()
                || object->property("item").value<QObject*>())
                continue;
            const auto* meta = object->metaObject();
            const int statusIndex = meta->indexOfProperty("status");
            bool loading = false;
            if (statusIndex >= 0) {
                const auto status = meta->property(statusIndex);
                bool valid = false;
                const int loadingValue = status.enumerator().keyToValue("Loading", &valid);
                loading = valid && status.read(object).toInt() == loadingValue;
            }
            if (loading || afterDrain > 0)
                pending.append(object);
        }
        qCDebug(qmlTeardownLog) << "pendingLoaders" << pending.size();
        // A parent cancellation can destroy a child in this snapshot.
        for (const auto& loader : pending) {
            if (loader) {
                qCDebug(qmlTeardownLog) << "cancelLoaderType"
                                       << loader->metaObject()->className();
                QQmlProperty::write(loader.data(), QStringLiteral("active"), false);
            }
        }
        // Finish remaining public incubators within the same deadline.
        // Do not dispatch global DeferredDelete events here: native windows
        // might already be queued for deletion, and their overlay must be
        // released in the ordered scene teardown below.
        while (controller->incubatingObjectCount() > 0 && !deadline.hasExpired())
            controller->incubateFor(10);
        qCDebug(qmlTeardownLog) << "afterCancellation" << controller->incubatingObjectCount();
        qCDebug(qmlTeardownLog) << "beforeDetach" << controller->incubatingObjectCount();
        // With no controller, new creation during teardown is synchronous.
        // Keep the existing popup/overlay lifetime boundary intact.
        engine.setIncubationController(nullptr);
    }

    // macOS / Qt 6.12: deleting QQuickWindow clears its contentItem
    // pointer before the QQuickRootItem (and its QQuickOverlay) is destroyed.
    // At that point QQuickItemPrivate::derefWindow() can access an invalid
    // window state. Detaching visual parents alone does not fix QObject
    // destruction order: the overlay still belongs to QQuickRootItem.
    const auto releaseWindowScene = [](QQuickWindow* const window) {
        if (!window) return;
        QQuickItem* const content = window->contentItem();
        if (!content) return;

        QQuickItem* applicationContent = nullptr;
        QQuickItem* internalControl = nullptr;

        // ApplicationWindow binds its public padding to the internal
        // content control's SafeArea. Detaching/destroying that control emits
        // marginsChanged while its destructor is running (Qt 6.12).
        // Freeze the four live values before any scene item is destroyed.
        // QQmlProperty::write removes the property binding even for an
        // unchanged value; no layout or runtime policy changes before exit.
        if (window->inherits("QQuickApplicationWindow")) {
            for (const char* const name : {"topPadding", "bottomPadding", "leftPadding", "rightPadding"}) {
                const QQmlProperty padding{window, QString::fromLatin1(name)};
                if (padding.isValid() && padding.isWritable())
                    padding.write(padding.read());
            }

            // Qt 6.12 also connects the root item's attached SafeArea
            // marginsChanged directly to ApplicationWindowPrivate::relayout.
            // It is independent of the padding bindings. During destruction,
            // derefWindow emits that signal after the private control is gone.
            // Disconnect only this sender/signal/receiver, not other observers.
            for (QObject* const child : content->children()) {
                if (!child->inherits("QQuickSafeArea"))
                    continue;
                const auto* const meta = child->metaObject();
                const int index = meta->indexOfSignal("marginsChanged()");
                if (index >= 0)
                    QObject::disconnect(child, meta->method(index), window, QMetaMethod{});
            }

            // QQuickApplicationWindowPrivate owns a raw control pointer.
            // Leave its internal control and content item to Qt; destroy
            // application-owned scene children, not the framework container.
            applicationContent = window->property("contentItem").value<QQuickItem*>();
            if (applicationContent && applicationContent != content
                && applicationContent->parentItem()
                && applicationContent->parentItem()->parentItem() == content) {
                internalControl = applicationContent->parentItem();
            }
        }

        window->setPersistentGraphics(true);
        window->setPersistentSceneGraph(true);

        // Destroy application content while the native QQuickWindow and its
        // overlay are valid. Its QML-owned Popups and their attached bindings
        // then die with their owners instead of being invalidated individually.
        // Do not call setParentItem(nullptr): on macOS/Qt 6.12 it dispatches
        // QQuickOverlayAttached::setWindowAndParent() into stale connections.
        QList<QPointer<QQuickItem>> sceneItems;
        for (QQuickItem* const child : content->childItems()) {
            if (child && child != internalControl && !child->inherits("QQuickOverlay"))
                sceneItems.append(QPointer<QQuickItem>{child});
        }
        if (internalControl) {
            for (QQuickItem* const child : applicationContent->childItems())
                sceneItems.append(QPointer<QQuickItem>{child});
        }
        for (const QPointer<QQuickItem>& item : sceneItems) {
            if (item && (item->parentItem() == content
                         || (internalControl && item->parentItem() == applicationContent)))
                delete item.data();
        }
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);

        // Some Popups may be declared directly on ApplicationWindow and not
        // in the visual scene. They must be destroyed before the overlay.
        // Use QObject's window tree rather than contentItem's QObject tree:
        // QML ownership does not have to mirror visual parentItem ownership.
        QList<QPointer<QObject>> popups;
        for (QObject* const obj : window->findChildren<QObject*>(
                 QString{}, Qt::FindChildrenRecursively)) {
            if (obj && obj->inherits("QQuickPopup"))
                popups.append(QPointer<QObject>{obj});
        }
        for (qsizetype i = popups.size(); i > 0; --i) {
            QObject* const popup = popups.at(i - 1).data();
            if (!popup) {
                continue;
            }

            QObject* const owner = popup->parent();
            if (owner && owner->inherits("QQuickLoader")
                && owner->property("item").value<QObject*>() == popup) {
                // Loader keeps an internal pointer to its loaded Popup.
                // Deactivation clears that pointer and queues the Popup's
                // deletion while the window and overlay are still alive.
                QQmlProperty::write(owner, QStringLiteral("active"), false);
            } else {
                delete popup;
            }
        }
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);

        // Delete overlays before QQuickWindow clears its contentItem pointer
        // in the window destructor. Never detach surviving scene items:
        // visual reparenting invokes unsafe QQuickOverlayAttached callbacks.
        QList<QPointer<QObject>> overlays;
        for (QObject* const obj : content->children()) {
            if (obj && obj->inherits("QQuickOverlay"))
                overlays.append(QPointer<QObject>{obj});
        }
        for (const QPointer<QObject>& overlay : overlays) {
            if (overlay)
                delete overlay.data();
        }
    };

    // Multiple QML roots/windows can coexist. Each needs its own Popup and
    // Overlay teardown while its QQuickWindow is still fully valid.
    // engine.rootObjects() is authoritative. Do not dereference a raw
    // mainWindow pointer if its QML root was already destroyed on close.
    Q_UNUSED(mainWindow);
    for (const auto& root : guardedRoots(engine)) {
        if (auto* const window = qobject_cast<QQuickWindow*>(root.data()))
            releaseWindowScene(window);
    }
    qCDebug(qmlTeardownLog) << "afterSceneCleanup" << "roots" << engine.rootObjects().size();

    // Do not defer root deletion until the QQmlApplicationEngine destructor:
    // its referenced runtime may already have been released by then.
    // deleteLater() is invalid here because the main event loop has stopped.
    // A root destruction handler can release another root. The engine's
    // snapshot contains raw pointers, so guard every entry before deletion.
    for (const auto& root : guardedRoots(engine)) {
        if (root)
            delete root.data();
    }

    // Drain deferred child cleanup while Qt still has a GUI dispatcher;
    // never restart the event loop or admit new network requests.
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    engine.collectGarbage();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    // Reattach only to read the public count, not to finalize objects whose
    // creation contexts have already been destroyed. Qt's engine warning
    // tracks a wider creation counter, including deferred control properties.
    if (qmlTeardownLog().isDebugEnabled()) {
        engine.setIncubationController(&finalController);
        qCDebug(qmlTeardownLog) << "afterRootCleanup"
                              << finalController.incubatingObjectCount()
                              << "roots" << engine.rootObjects().size();
        engine.setIncubationController(nullptr);
    }
}
} // namespace genycaster::ui::bootstrap
