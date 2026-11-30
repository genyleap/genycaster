#include <QByteArray>
#include <QCoreApplication>
#include <QGuiApplication>
#include <QEventLoop>
#include <QTimer>
#include <QObject>
#include <QPointer>
#include <QQmlApplicationEngine>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlPropertyMap>
#include <QHostAddress>
#include <QTcpServer>
#include <QMetaProperty>
#include <QQmlIncubator>
#include <QQuickWindow>
#include <QQuickItem>
#include <QUrl>
#include <array>
#include <atomic>
#include <memory>
#include <QDebug>

import genycaster.ui.bootstrap.teardown;

namespace {
struct WindowOrder {
    int popupsExpected = 0;
    int sceneItemsExpected = 0;
    int sceneItemsDestroyed = 0;
    int popupsDestroyed = 0;
    int overlaysDestroyed = 0;
    int windowsDestroyed = 0;
    QPointer<QQuickItem> internalControl;
    bool orderValid = true;
};

// A QML root's compilation may complete asynchronously even for loadData.
// This is a fixture-only wait, never part of production shutdown.
bool waitForRoots(QQmlApplicationEngine& engine, qsizetype expected)
{
    if (engine.rootObjects().size() == expected) return true;
    QEventLoop loop;
    QTimer watchdog;
    watchdog.setSingleShot(true);
    QObject::connect(&engine, &QQmlApplicationEngine::objectCreated,
                     &loop, [&] {
                         if (engine.rootObjects().size() >= expected) loop.quit();
                     });
    QObject::connect(&engine, &QQmlApplicationEngine::objectCreationFailed,
                     &loop, &QEventLoop::quit);
    QObject::connect(&watchdog, &QTimer::timeout, &loop, &QEventLoop::quit);
    watchdog.start(3'000);
    loop.exec();
    return engine.rootObjects().size() == expected;
}

std::atomic_int nullBindingErrors{0};
QtMessageHandler previousMessageHandler = nullptr;
void observeQmlWarnings(QtMsgType type, const QMessageLogContext& context, const QString& message)
{
    if (type == QtWarningMsg && message.contains(QStringLiteral("TypeError: Cannot")))
        nullBindingErrors.fetch_add(1, std::memory_order_relaxed);
    if (previousMessageHandler)
        previousMessageHandler(type, context, message);
}
}

int main(int argc, char** argv)
{
    QGuiApplication app(argc, argv);
    previousMessageHandler = qInstallMessageHandler(observeQmlWarnings);
    std::array<WindowOrder, 2> order{};
    QQmlApplicationEngine engine;
    // Build the same Qt Quick Controls overlay hierarchy implicated by the
    // macOS 27/Qt 6.12 crash, not a bare Window without any Popup.
    engine.loadData(QByteArrayLiteral(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "ApplicationWindow { objectName: \"teardownWindow\"; visible: true;"
        " width: 180; height: 120;"
        " SafeArea.additionalMargins: Qt.margins(0, 20, 0, 16);"
        " Item { id: owner; anchors.fill: parent;"
        " property bool anyPopupOpen: (confirmation && confirmation.opened) || (more && more.opened);"
        " Popup { id: confirmation; width: 80; height: 48; modal: true;"
        " visible: true; contentItem: Text { text: \"Approval\" } }"
        " Popup { id: more; width: 80; height: 48; modal: false;"
        " visible: true; contentItem: Text { text: \"More\" } } } }"),
        QUrl{QStringLiteral("inmemory:/teardown.qml")});
    // Some Qt backends finish QML loading on the next event-loop turn.
    // Wait for construction instead of treating deferred incubation as failure.
    if (!waitForRoots(engine, 1)) return 1;
    auto* const window = qobject_cast<QQuickWindow*>(engine.rootObjects().constFirst());
    if (!window) return 2;
    QPointer<QObject> tracked = window;

    // The overlay-hosted list survives the initial content cleanup. Its
    // button's hint must be released by the Loader before the overlay dies.
    engine.loadData(QByteArrayLiteral(R"QML(
        import QtQuick
        import QtQuick.Controls

        ApplicationWindow {
            id: secondWindow
            visible: true
            width: 220
            height: 150

            Popup {
                width: 85
                height: 50
                modal: true
                visible: true
                contentItem: Text { text: "More popups" }
            }

            // Match the shell's new non-visual lazy utility owner.
            // Visual parent and QObject ownership are deliberately distinct.
            Loader {
                id: utilityLoader
                objectName: "utilityLoader"
                active: true
                asynchronous: false
                sourceComponent: Component {
                    QtObject {
                        property Item dialog: Item {
                            objectName: "utilityController"
                            parent: secondWindow.Overlay.overlay
                            Popup {
                                objectName: "utilityPopup"
                                parent: secondWindow.Overlay.overlay
                                width: 80
                                height: 50
                                visible: true
                                contentItem: Text { text: "Utility" }
                            }
                        }
                    }
                }
            }

            ListView {
                id: hintList
                parent: secondWindow.Overlay.overlay
                width: 180
                height: 100

                Button {
                    parent: hintList.contentItem
                    width: 80
                    height: 40

                    Loader {
                        objectName: "hintLoader"
                        sourceComponent: Component {
                            Popup {
                                objectName: "loadedHint"
                                parent: secondWindow.Overlay.overlay
                                width: 60
                                height: 30
                                visible: true
                            }
                        }
                    }
                }
            }
        }
    )QML"),
        QUrl{QStringLiteral("inmemory:/second-teardown.qml")});
    if (!waitForRoots(engine, 2)) return 4;
    auto* const second = qobject_cast<QQuickWindow*>(engine.rootObjects().constLast());
    if (!second) return 5;
    QPointer<QObject> trackedSecond = second;
    const QPointer<QObject> hint = second->findChild<QObject*>(QStringLiteral("loadedHint"));
    if (!hint || !hint->parent()
        || hint->parent()->objectName() != QStringLiteral("hintLoader")) {
        return 10;
    }

    const QPointer<QObject> utility = second->findChild<QObject*>(QStringLiteral("utilityController"));
    const QPointer<QObject> utilityPopup = second->findChild<QObject*>(QStringLiteral("utilityPopup"));
    if (!utility || !utilityPopup) return 17;
    const auto* utilityItem = qobject_cast<QQuickItem*>(utility.data());
    if (!utilityItem || !utilityItem->parentItem()
        || !utilityItem->parentItem()->inherits("QQuickOverlay")) return 18;

    int overlays = 0;
    int index = 0;
    for (QQuickWindow* const itemWindow : {window, second}) {
        WindowOrder* const state = &order.at(index++);
        QQuickItem* const content = itemWindow->contentItem();
        if (!content) return 6;

        for (QObject* const child : itemWindow->findChildren<QObject*>()) {
            if (!child || !child->inherits("QQuickPopup")) continue;
            ++state->popupsExpected;
            QObject::connect(child, &QObject::destroyed, &app,
                [state] {
                    if (state->overlaysDestroyed != 0)
                        state->orderValid = false;
                    ++state->popupsDestroyed;
                });
        }
        auto* const appContent = itemWindow->property("contentItem").value<QQuickItem*>();
        if (!appContent || appContent == content || !appContent->parentItem()) return 33;
        state->internalControl = appContent->parentItem();
        QList<QQuickItem*> sceneChildren = content->childItems();
        sceneChildren.removeAll(state->internalControl.data());
        sceneChildren.append(appContent->childItems());
        for (QQuickItem* const child : sceneChildren) {
            if (!child || child->window() != itemWindow) continue;
            if (child->inherits("QQuickOverlay")) {
                ++overlays;
                QObject::connect(child, &QObject::destroyed, &app,
                    [state] {
                        if (!state->internalControl
                            || state->popupsDestroyed != state->popupsExpected
                            || state->sceneItemsDestroyed != state->sceneItemsExpected)
                            state->orderValid = false;
                        ++state->overlaysDestroyed;
                    });
            } else {
                ++state->sceneItemsExpected;
                QObject::connect(child, &QObject::destroyed, &app,
                    [state] {
                        if (state->overlaysDestroyed != 0)
                            state->orderValid = false;
                        ++state->sceneItemsDestroyed;
                    });
            }
        }
        QObject::connect(itemWindow, &QObject::destroyed, &app,
            [state] {
                if (state->overlaysDestroyed != 1)
                    state->orderValid = false;
                ++state->windowsDestroyed;
            });
    }
    if (overlays != 2 || order[0].sceneItemsExpected < 1
        || order[0].popupsExpected < 2 || order[1].popupsExpected < 1)
        return 7;

    QTimer::singleShot(0, &app, &QCoreApplication::quit);
    if (app.exec() != 0 || !tracked || !trackedSecond || !hint) {
        return 11;
    }

    // Queue an object after the last frame so the teardown, rather than the
    // window's incubation timer, must advance it while the engine is live.
    QQmlIncubationController controller{};
    engine.setIncubationController(&controller);
    QQmlComponent component{&engine};
    component.setData(QByteArrayLiteral("import QtQuick\nItem {}"), QUrl{});
    QQmlIncubator pending{QQmlIncubator::Asynchronous};
    component.create(pending);
    if (!pending.isLoading() || controller.incubatingObjectCount() != 1) return 12;

    // Model the last native window detaching its controller before the
    // composition root gets control back from exec(). The engine still
    // owns its pending incubation; teardown must recover and complete it.
    engine.setIncubationController(nullptr);
    if (!pending.isLoading()) return 14;

    // The native composition root calls this after the GUI event loop returns.
    genycaster::ui::bootstrap::releaseQmlRoots(engine, window);
    const std::unique_ptr<QObject> completed{pending.object()};
    if (!completed || !pending.isReady() || engine.incubationController()) return 13;
    if (tracked || trackedSecond || !engine.rootObjects().isEmpty()) return 3;
    if (utility || utilityPopup) return 19;
    for (const WindowOrder& state : order) {
        if (!state.orderValid
            || state.sceneItemsDestroyed != state.sceneItemsExpected
            || state.popupsDestroyed != state.popupsExpected
            || state.overlaysDestroyed != 1 || state.windowsDestroyed != 1
            || state.internalControl)
            return 8;
    }
    if (nullBindingErrors.load(std::memory_order_relaxed) != 0) return 9;

    // A second idle engine must be a safe no-op.
    QQmlApplicationEngine empty;
    genycaster::ui::bootstrap::releaseQmlRoots(empty, nullptr);

    // Destruction callbacks can release sibling roots. A raw-pointer snapshot
    // of rootObjects() would then attempt to delete a dangling entry.
    QQmlApplicationEngine siblings;
    siblings.loadData("import QtQml\nQtObject {}", QUrl{"inmemory:/sibling-a.qml"});
    if (!waitForRoots(siblings, 1)) return 15;
    siblings.loadData("import QtQml\nQtObject {}", QUrl{"inmemory:/sibling-b.qml"});
    if (!waitForRoots(siblings, 2)) return 15;
    QPointer<QObject> siblingA = siblings.rootObjects().constFirst();
    QPointer<QObject> siblingB = siblings.rootObjects().constLast();
    QObject::connect(siblingA.data(), &QObject::destroyed, &app,
        [&siblingB] { delete siblingB.data(); });
    genycaster::ui::bootstrap::releaseQmlRoots(siblings, nullptr);
    if (siblingA || siblingB || !siblings.rootObjects().isEmpty()) return 16;

    // A component fetch can be Loading before any object incubator exists.
    // Use an isolated loopback listener that never sends a response; no
    // external network or timing-dependent fetch completion is needed.
    QTcpServer stalledServer;
    if (!stalledServer.listen(QHostAddress::LocalHost, 0)) return 20;
    const std::unique_ptr<QQmlPropertyMap> marker{QQmlPropertyMap::create()};
    marker->insert(QStringLiteral("cancelled"), false);
    marker->insert(QStringLiteral("visualCancelled"), false);
    QObject visualOwner;
    QQmlIncubationController waitingController;
    QQmlApplicationEngine waiting;
    waiting.setIncubationController(&waitingController);
    waiting.rootContext()->setContextProperty(QStringLiteral("marker"), marker.get());
    const QByteArray source = QStringLiteral(R"QML(
        import QtQuick
        Item {
            Loader {
                objectName: "waitingLoader"
                asynchronous: true
                source: "http://127.0.0.1:%1/Pending.qml"
                onActiveChanged: if (!active) marker.cancelled = true
            }
            Loader {
                objectName: "visualLoader"
                asynchronous: true
                source: "http://127.0.0.1:%1/VisualPending.qml"
                onActiveChanged: if (!active) marker.visualCancelled = true
            }
        }
    )QML").arg(stalledServer.serverPort()).toUtf8();
    waiting.loadData(source, QUrl{QStringLiteral("inmemory:/waiting-loader.qml")});
    if (!waitForRoots(waiting, 1)) return 21;
    const QPointer<QObject> waitingLoader =
        waiting.rootObjects().first()->findChild<QObject*>(QStringLiteral("waitingLoader"));
    if (!waitingLoader || waitingController.incubatingObjectCount() != 0) return 22;
    const auto* meta = waitingLoader->metaObject();
    const auto status = meta->property(meta->indexOfProperty("status"));
    bool valid = false;
    if (status.read(waitingLoader.data()).toInt()
        != status.enumerator().keyToValue("Loading", &valid) || !valid) return 23;
    const QPointer<QQuickItem> visualLoader =
        waiting.rootObjects().first()->findChild<QQuickItem*>(QStringLiteral("visualLoader"));
    if (!visualLoader || !visualLoader->parentItem()) return 26;
    visualLoader->setParent(&visualOwner);
    if (visualLoader->parentItem() != waiting.rootObjects().first()) return 27;
    if (marker->value(QStringLiteral("cancelled")).toBool()
        || marker->value(QStringLiteral("visualCancelled")).toBool()) return 24;
    genycaster::ui::bootstrap::releaseQmlRoots(waiting, nullptr);
    if (waitingLoader || !marker->value(QStringLiteral("cancelled")).toBool()
        || waiting.incubationController() || !waiting.rootObjects().isEmpty()) return 25;
    if (!marker->value(QStringLiteral("visualCancelled")).toBool()) return 28;
    if (visualLoader) delete visualLoader.data();

    // A live asynchronous route can contain nested asynchronous loaders.
    // Finish both while their contexts are alive, without another GUI turn.
    const std::unique_ptr<QQmlPropertyMap> nestedMarker{QQmlPropertyMap::create()};
    nestedMarker->insert(QStringLiteral("outerReady"), false);
    nestedMarker->insert(QStringLiteral("innerReady"), false);
    QQmlIncubationController nestedController;
    QQmlApplicationEngine nested;
    nested.setIncubationController(&nestedController);
    nested.rootContext()->setContextProperty(QStringLiteral("marker"), nestedMarker.get());
    nested.loadData(R"QML(
        import QtQuick
        Item {
            Loader {
                objectName: "pendingRoute"
                active: false
                asynchronous: true
                sourceComponent: Component {
                    Item {
                        Component.onCompleted: marker.outerReady = true
                        Loader {
                            asynchronous: true
                            sourceComponent: Component {
                                Item {
                                    Component.onCompleted: marker.innerReady = true
                                    Repeater { model: 80; delegate: Rectangle { width: 10; height: 10 } }
                                }
                            }
                        }
                    }
                }
            }
        }
    )QML", QUrl{QStringLiteral("inmemory:/pending-route.qml")});
    if (!waitForRoots(nested, 1)) return 29;
    const QPointer<QObject> pendingRoute = nested.rootObjects().first()->findChild<QObject*>(
        QStringLiteral("pendingRoute"));
    if (!pendingRoute || !pendingRoute->setProperty("active", true)
        || nestedController.incubatingObjectCount() == 0) return 30;
    if (nestedMarker->value(QStringLiteral("outerReady")).toBool()) return 31;
    genycaster::ui::bootstrap::releaseQmlRoots(nested, nullptr);
    if (pendingRoute || !nested.rootObjects().isEmpty() || nested.incubationController()
        || !nestedMarker->value(QStringLiteral("outerReady")).toBool()
        || !nestedMarker->value(QStringLiteral("innerReady")).toBool()) return 32;
    return 0;
}
