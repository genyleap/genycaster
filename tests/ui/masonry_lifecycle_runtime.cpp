#include "../../ui/app/social/feed_rows.hpp"

#include <QDebug>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QDir>
#include <QGuiApplication>
#include <QPointer>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QJSValue>
#include <QQmlPropertyMap>
#include <QQuickItem>
#include <QQuickWindow>
#include <QTemporaryDir>
#include <QTest>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <memory>
#include <source_location>
#include <vector>

namespace {
std::atomic_int lifecycleWarnings{0};
QtMessageHandler previousHandler{nullptr};
void observeWarnings(QtMsgType type, const QMessageLogContext& context, const QString& message)
{
    if (type == QtWarningMsg || type == QtCriticalMsg) {
        if (message.contains("Binding loop") || message.contains("ReferenceError:")
            || message.contains("TypeError:") || message.contains("during incubation")
            || message.contains("items in the process"))
            lifecycleWarnings.fetch_add(1, std::memory_order_relaxed);
    }
    if (previousHandler) previousHandler(type, context, message);
}
void require(const bool condition,
             const std::source_location location = std::source_location::current())
{
    if (!condition)
        qFatal("Magazine QML lifecycle failed at %s:%u", location.file_name(), location.line());
}
QUrl writeQml(const QTemporaryDir& directory, const QString& name, const QByteArray& content)
{
    QFile file{directory.filePath(name)};
    require(file.open(QIODevice::WriteOnly));
    require(file.write(content)==content.size());
    file.close();
    return QUrl::fromLocalFile(file.fileName());
}
QList<QQuickItem*> namedItems(QQuickItem* root, const QString& name)
{
    QList<QQuickItem*> result;
    if (root->objectName()==name) result.append(root);
    for (auto* child:root->childItems()) result.append(namedItems(child,name));
    return result;
}
QVariantList sourceRows(const int count, const QString& scope)
{
    QVariantList rows;
    rows.reserve(count);
    for (int i=0;i<count;++i)
        rows.append(QVariantMap{{"stableKey",scope+QString::number(i)},
            {"revisionKey","1"},{"presentationKind","conversation"},{"mediaLayoutKind","other"}});
    return rows;
}
}

int main(int argc, char** argv)
{
    QGuiApplication app{argc,argv};
    require(app.arguments().size()==2);
    const QString wallPath=QFileInfo(app.arguments().at(1)).absoluteFilePath();
    require(QFileInfo::exists(wallPath));
    previousHandler=qInstallMessageHandler(observeWarnings);
    {
        QTemporaryDir qml;
        require(qml.isValid());
        qmlRegisterType<FeedRowsModel>("Farcaster.Client",1,0,"FeedRowsModel");
        qmlRegisterType<MasonryWindowModel>("Farcaster.Client",1,0,"MasonryWindowModel");
        // Only visual chrome is substituted. The production wall, native
        // source/window models, actual Loaders, Repeater and timers are used.
        qmlRegisterSingletonType(writeQml(qml,"Theme.qml",R"QML(
pragma Singleton
import QtQuick
QtObject {
    property int space3: 12
    property int uiDirection: Qt.LeftToRight
    property bool neonEnabled: false
    property bool reduceMotion: true
    property int motionStandard: 0
    property color surfaceRaised: "gray"
    property real curveContainer: 0.6
    function scaleUi(value) { return value }
}
)QML"),"Farcaster.Client",1,0,"Theme");
        qmlRegisterType(writeQml(qml,"Superellipse.qml",R"QML(
import QtQuick
Rectangle {
    property color fillColor: "gray"
    property real borderWidth: 0
    property real curveDepth: 0
    color: fillColor
}
)QML"),"Farcaster.Client",1,0,"Superellipse");
        qmlRegisterType(writeQml(qml,"CastSkeleton.qml",R"QML(
import QtQuick
Item {
    property bool mediaPreview: false
    property bool animate: false
    implicitHeight: 160
    Rectangle { anchors.fill: parent; color: "lightgray" }
}
)QML"),"Farcaster.Client",1,0,"CastSkeleton");
        qmlRegisterType(writeQml(qml,"GenyScrollBar.qml",R"QML(
import QtQuick.Controls
ScrollBar {}
)QML"),"Farcaster.Client",1,0,"GenyScrollBar");
        qmlRegisterType(QUrl::fromLocalFile(wallPath),"Fixture",1,0,"FeedMasonryView");
        const std::unique_ptr<QQmlPropertyMap> controller{QQmlPropertyMap::create()};
        controller->insert("shuttingDown",false);
        controller->insert("stallDiagnosticsEnabled",false);
        QQmlEngine engine;
        engine.rootContext()->setContextProperty("renderingController",controller.get());
        // Extract the actual production chrome bindings, then exercise them
        // with both real view types. The inactive reader must own neither
        // header nor footer, including after repeated layout switches.
        QFile feedSurface{QFileInfo(wallPath).dir().filePath("FeedSurface.qml")};
        require(feedSurface.open(QIODevice::ReadOnly));
        const QString feedQml = QString::fromUtf8(feedSurface.readAll());
        const auto chromeBindings = [&](const QString& marker) {
            const auto start = feedQml.indexOf(marker);
            require(start >= 0);
            const auto footer = feedQml.indexOf(QStringLiteral("        footer:"), start);
            require(footer > start);
            const auto end = feedQml.indexOf(u'\n', footer);
            require(end > footer);
            return feedQml.mid(start, end - start);
        };
        auto chromeQml = QStringLiteral(R"QML(
import QtQuick
import Farcaster.Client 1.0
import Fixture 1.0
Window {
    id: root
    visible: true
    width: 640
    height: 480
    property bool magazineEnabled: true
    property bool socialMode: false
    Component { id: feedHeaderComponent; Item { implicitHeight: 50; height: implicitHeight } }
    Component { id: feedFooterComponent; Item { implicitHeight: 30; height: implicitHeight } }
    ListView {
        objectName: "timelineChrome"
        anchors.fill: parent
        visible: !root.magazineEnabled
        // TIMELINE_CHROME
    }
    FeedMasonryView {
        objectName: "magazineChrome"
        anchors.fill: parent
        visible: root.magazineEnabled
        // MAGAZINE_CHROME
    }
}
)QML");
        chromeQml.replace(QStringLiteral("        // TIMELINE_CHROME"),
                          chromeBindings(QStringLiteral("        header: !root.magazineEnabled")));
        chromeQml.replace(QStringLiteral("        // MAGAZINE_CHROME"),
                          chromeBindings(QStringLiteral("        header: root.magazineEnabled")));
        {
            QQmlComponent chrome{&engine};
            chrome.setData(chromeQml.toUtf8(), QUrl{});
            if (chrome.isError()) qWarning().noquote() << chrome.errorString();
            require(chrome.isReady());
            std::unique_ptr<QObject> shell{chrome.create()};
            require(bool(shell));
            auto* timeline = shell->findChild<QQuickItem*>("timelineChrome");
            auto* magazine = shell->findChild<QQuickItem*>("magazineChrome");
            require(timeline && magazine);
            const auto item = [](QObject* view, const char* name) {
                return view->property(name).value<QObject*>();
            };
            for (const bool magazineEnabled : {true, false, true, false}) {
                require(shell->setProperty("magazineEnabled", magazineEnabled));
                auto* active = magazineEnabled ? magazine : timeline;
                auto* inactive = magazineEnabled ? timeline : magazine;
                require(QTest::qWaitFor([&] {
                    return item(active, "headerItem") && item(active, "footerItem")
                        && !item(inactive, "headerItem") && !item(inactive, "footerItem");
                }, 3000));
                require(item(active, "headerItem")->property("height").toReal() == 50);
                require(item(active, "footerItem")->property("height").toReal() == 30);
            }
            require(shell->setProperty("socialMode", true));
            require(QTest::qWaitFor([&] {
                return !item(timeline, "headerItem") && !item(magazine, "headerItem")
                    && item(timeline, "footerItem");
            }, 3000));
            qInfo("Feed chrome: exactly one active header/footer across four layout switches");
        }
        QQmlComponent component{&engine};
        component.setData(R"QML(
import QtQuick
import Farcaster.Client 1.0
import Fixture 1.0
Window {
    id: window
    visible: true
    width: 1040
    height: 600
    FeedRowsModel { id: source; objectName: "sourceRows" }
    property var signerLabels: source.signerKeys.map(key => key.slice(0, 12))
    property int selectedAppIndex: source.appFids.indexOf("18446744073709551615")
    FeedMasonryView {
        id: wall
        objectName: "wall"
        anchors.fill: parent
        model: source
        targetCardWidth: 420
        maximumColumns: 3
        cacheBuffer: 400
        property bool holdFixtureCards: false
        function appendFixtureContinuation() {
            const prefix = []
            for (let i = 0; i < source.count; ++i) prefix.push(source.keyAt(i))
            return source.appendContinuation(prefix, [
                {stableKey: "replacement:200", revisionKey: "1", presentationKind: "conversation", mediaLayoutKind: "other"},
                {stableKey: "replacement:201", revisionKey: "1", presentationKind: "conversation", mediaLayoutKind: "other"}])
        }
        estimateHeight: function(key,kind,media,width) {
            return Number(key.split(":")[1]) % 2 === 0 ? 140 : 260
        }
        delegate: Component {
            Item {
                objectName: "fixtureCard"
                // Real CastItem contains visibility-dependent text and Layout
                // bindings. Measuring an explicitly hidden ready card would
                // never yield its actual paint extent.
                implicitHeight: visible ? (parent && parent.rowIndex % 2 === 0 ? 140 : 260) : 0
                height: implicitHeight
                property real magazinePaintHeight: implicitHeight
                property bool incubating: wall.holdFixtureCards && parent && parent.rowIndex === 250
                Loader {
                    asynchronous: true
                    sourceComponent: Component {
                        Item {
                            Repeater {
                                model: 20
                                Rectangle { width: 12; height: 12; color: "steelblue" }
                            }
                        }
                    }
                }
            }
        }
    }
}
)QML", QUrl::fromLocalFile(qml.filePath("Fixture.qml")));
        require(QTest::qWaitFor([&]{return component.isReady()||component.isError();},3000));
        if(component.isError()) qWarning().noquote()<<component.errorString();
        require(component.isReady());
        std::unique_ptr<QObject> object{component.create()};
        auto* window=qobject_cast<QQuickWindow*>(object.get());
        require(window!=nullptr);
        auto* wall=window->findChild<QQuickItem*>("wall");
        auto* source=window->findChild<FeedRowsModel*>("sourceRows");
        require(wall&&source);
        source->updateFilterOptions({QVariantMap{
            {"signerPublicKeyHex", QStringLiteral("0x") + QString(64, u'a')},
            {"sourceAppFid", "18446744073709551615"}}, QVariantMap{{"sourceAppFid", "2"}}});
        require(window->property("selectedAppIndex").toInt() == 1);
        require(window->property("signerLabels").value<QJSValue>().toVariant().toList()
            == QVariantList{QStringLiteral("0xaaaaaaaaaa")});
        auto* layout=wall->findChild<MasonryWindowModel*>("masonryWindowModel");
        require(layout&&layout->sourceModel()==source);
        require(QTest::qWaitFor([&]{return window->isExposed();},3000));
        const auto slotItems=[&]{return namedItems(wall,"masonrySlot");};
        int deferredStarts = 0;
        QObject::connect(layout, &QAbstractItemModel::rowsInserted, wall,
            [&](const QModelIndex&, int first, int last) {
                for (int i = first; i <= last; ++i) {
                    const auto key = layout->index(i, 0).data(MasonryWindowModel::StableKeyRole).toString();
                    for (auto* slot : slotItems()) {
                        if (slot->property("stableKey").toString() != key) continue;
                        const auto* card = slot->findChild<QQuickItem*>("masonryCast");
                        const auto* skeleton = slot->findChild<QQuickItem*>("masonrySkeleton");
                        require(card && skeleton);
                        require(!card->property("active").toBool());
                        require(!skeleton->property("active").toBool());
                        ++deferredStarts;
                    }
                }
            });
        require(source->reconcile(sourceRows(500,"fixture:")));
        auto settled=[&](const int index) {
            const auto liveSlots=slotItems();
            if(layout->windowIndexForSource(index)<0 || liveSlots.size()!=layout->count()) return false;
            bool targetReady=false;
            for(auto* slot:liveSlots) {
                if(slot->property("retiring").toBool()) {
                    if (!slot->property("parked").toBool()) return false;
                    if (slot->isVisible() || slot->isEnabled()) return false;
                    continue;
                }
                if(slot->property("sourceIndex").toInt()==index) {
                    targetReady=slot->property("cardReady").toBool();
                    if (targetReady) {
                        const auto* card = slot->findChild<QQuickItem*>("masonryCast");
                        const auto* skeleton = slot->findChild<QQuickItem*>("masonrySkeleton");
                        require(card && card->isVisible() && card->isEnabled()
                                && card->opacity() == 1);
                        require(skeleton && !skeleton->isVisible()
                                && skeleton->opacity() == 0);
                    }
                }
            }
            return targetReady;
        };
        require(QTest::qWaitFor([&]{return settled(0);},5000));
        require(layout->count()<70);
        require(layout->geometryAt(499).value("stableKey").toString()=="fixture:499");
        int requestedJump{-1};
        int synchronousAdmissions{0};
        QObject::connect(layout,&QAbstractItemModel::rowsInserted,wall,
            [&](const QModelIndex&, int first, int last) {
                if (requestedJump < 0) return;
                const auto target = layout->geometryAt(requestedJump);
                require(!target.isEmpty());
                const auto maximum = std::max(0.0, wall->property("contentHeight").toDouble()
                    - wall->height());
                const auto expected = std::clamp(target.value("y").toDouble(), 0.0, maximum);
                require(std::abs(wall->property("contentY").toDouble() - expected) <= 1.0);
                synchronousAdmissions += last - first + 1;
            });
        auto jump=[&](const int index){
            requestedJump = index;
            require(QMetaObject::invokeMethod(wall,"positionViewAtIndex",
                Q_ARG(QVariant,QVariant{index}),Q_ARG(QVariant,QVariant{0})));
            requestedJump = -1;
        };
        std::vector<double> latencies;
        int maxSlots=layout->count();
        QObject::connect(layout,&MasonryWindowModel::countChanged,wall,[&]{
            maxSlots=std::max(maxSlots,layout->count());
        });
        for(const int index:{400,10,300,25,480,100,450,0,390,20,200,0}){
            QElapsedTimer timer;
            timer.start();
            jump(index);
            require(QTest::qWaitFor([&]{return settled(index);},5000));
            latencies.push_back(static_cast<double>(timer.nsecsElapsed())/1e6);
            require(layout->count()<70);
        }
        require(synchronousAdmissions > 0);
        require(deferredStarts > 0);
        qInfo() << "Magazine deferred rich Loader starts outside rowsInserted:" << deferredStarts;
        // A nearby reversal returns the original live object instead of
        // destroying it and reconstructing its rich delegate tree.
        // Make this phase independent of the earlier cold-jump timings.
        // The fixture card heights are deterministic; seed exactly those
        // samples only after the cold-jump benchmark has completed.
        const auto width = wall->property("committedCardWidth").toReal();
        for (int i = 0; i < source->count(); ++i) {
            layout->retainHeight(QStringLiteral("fixture:") + QString::number(i),
                                 QStringLiteral("1"), width, i % 2 == 0 ? 140 : 260, true);
        }
        jump(0);
        QHash<QString, QPointer<QQuickItem>> beforeReverse;
        require(QTest::qWaitFor([&] {
            if (!settled(0)) return false;
            const auto top = wall->property("contentY").toReal();
            const auto entering = wall->property("cacheBuffer").toReal();
            // A ready target alone does not mean that the prefetch runway
            // has been admitted. In particular, an instrumented build can
            // still be draining and incubating the final batch.
            for (int i = 0; i < source->count(); ++i) {
                const auto geometry = layout->geometryAt(i);
                const auto y = geometry.value("y").toReal();
                const auto height = geometry.value("height").toReal();
                if (y + height >= top - entering && y <= top + wall->height() + entering
                    && layout->windowIndexForSource(i) < 0) return false;
            }
            for (auto* slot : slotItems()) {
                if (slot->property("retiring").toBool()) {
                    if (!slot->property("parked").toBool()) return false;
                    continue;
                }
                if (!slot->property("cardReady").toBool()
                    || slot->property("retirementProtected").toBool()) return false;
            }
            return true;
        },5000));
        for (auto* slot : slotItems()) {
            if (!slot->property("retiring").toBool())
                beforeReverse.insert(slot->property("stableKey").toString(), slot);
        }
        // Choose a destination from measured geometry rather than assuming
        // that source index 18 lies beyond the retention boundary.
        const auto first = layout->geometryAt(0);
        const auto firstBottom = first.value("y").toReal() + first.value("height").toReal();
        const auto parkMinimum = firstBottom + wall->property("retentionBuffer").toReal();
        const auto parkMaximum = parkMinimum + wall->height();
        const auto ideal = (parkMinimum + parkMaximum) / 2;
        int nearbyIndex = -1;
        qreal bestDistance = wall->height();
        for (int i = 1; i < source->count(); ++i) {
            const auto y = layout->geometryAt(i).value("y").toReal();
            if (y <= parkMinimum || y >= parkMaximum) continue;
            if (std::abs(y - ideal) < bestDistance) {
                nearbyIndex = i;
                bestDistance = std::abs(y - ideal);
            }
        }
        require(nearbyIndex >= 0);
        jump(nearbyIndex);
        require(QTest::qWaitFor([&] {
            if (!settled(nearbyIndex)) return false;
            const auto live = slotItems();
            return std::ranges::any_of(live, [](QQuickItem* slot) {
                return slot->property("parked").toBool();
            });
        },5000));
        QHash<QString, QPointer<QQuickItem>> pooled;
        for (auto* slot : slotItems()) {
            if (!slot->property("parked").toBool()) continue;
            const auto key=slot->property("stableKey").toString();
            require(beforeReverse.value(key)==slot);
            require(!slot->isVisible() && !slot->isEnabled());
            pooled.insert(key,slot);
        }
        require(!pooled.isEmpty() && pooled.size()<=4);
        jump(0);
        require(QTest::qWaitFor([&]{return settled(0);},5000));
        int reused=0;
        for (auto* slot : slotItems()) {
            const auto key=slot->property("stableKey").toString();
            if (!pooled.contains(key) || slot->property("retiring").toBool()) continue;
            require(pooled.value(key)==slot);
            ++reused;
        }
        require(reused>0);
        qInfo() << "Magazine same-identity warm pool reused" << reused;

        // A revision arriving while the reader is idle must drain a stale
        // parked identity without another scroll or a full geometry rebuild.
        jump(nearbyIndex);
        QPointer<QQuickItem> staleParked;
        int staleIndex = -1;
        require(QTest::qWaitFor([&] {
            if (!settled(nearbyIndex)) return false;
            for (auto* slot : slotItems()) {
                if (!slot->property("parked").toBool()) continue;
                staleParked = slot;
                staleIndex = slot->property("sourceIndex").toInt();
                return true;
            }
            return false;
        },5000));
        source->setProperty(staleIndex, QStringLiteral("revisionKey"), QStringLiteral("2"));
        require(staleParked); // retirement is deferred outside the dataChanged handler
        require(QTest::qWaitFor([&] { return !staleParked; },5000));
        jump(0);
        require(QTest::qWaitFor([&] {
            if (!settled(staleIndex)) return false;
            const auto live = slotItems();
            return std::ranges::any_of(live, [staleIndex](QQuickItem* slot) {
                return slot->property("sourceIndex").toInt() == staleIndex
                    && slot->property("revisionKey").toString() == QStringLiteral("2")
                    && !slot->property("retiring").toBool();
            });
        },5000));
        qInfo() << "Magazine stale parked revision retired while idle";
        // Real flicking must narrow speculative admissions without changing
        // the retention margin or canceling an existing visible card.
        const auto idleBuffer = wall->property("cacheBuffer").toReal();
        const auto retentionBuffer = wall->property("retentionBuffer").toReal();
        int motionAdmissions{0};
        int motionRetirements{0};
        const auto observeRetirement = QObject::connect(layout, &QAbstractItemModel::rowsRemoved,
            wall, [&](const QModelIndex&, int first, int last) {
                if (!wall->property("moving").toBool()) return;
                require(wall->property("retiredSlotsPerPass").toInt() == 1);
                require(last == first);
                ++motionRetirements;
            });
        const auto observeMotion = QObject::connect(layout, &QAbstractItemModel::rowsInserted,
            wall, [&](const QModelIndex&, int first, int last) {
                if (!wall->property("moving").toBool()) return;
                const auto top = wall->property("contentY").toReal();
                const auto buffer = wall->property("motionAdmissionBuffer").toReal();
                for (int row = first; row <= last; ++row) {
                    const auto index = layout->index(row, 0);
                    const auto y = layout->data(index, MasonryWindowModel::CardYRole).toReal();
                    const auto height = layout->data(index, MasonryWindowModel::CardHeightRole).toReal();
                    require(y + height >= top - buffer - 1.0);
                    require(y <= top + wall->height() + buffer + 1.0);
                    ++motionAdmissions;
                }
            });
        // Exercise eviction, not just admission inside the retention margin.
        require(wall->setProperty("flickDeceleration", 650.0));
        require(QMetaObject::invokeMethod(wall, "flick", Q_ARG(qreal, 0.0),
                                          Q_ARG(qreal, -2200.0)));
        require(QTest::qWaitFor([&] {
            return wall->property("moving").toBool()
                && wall->property("motionAdmissionBuffer").isValid()
                && wall->property("motionAdmissionBuffer").toReal() < idleBuffer;
        }, 1000));
        require(wall->property("retentionBuffer").toReal() == retentionBuffer);
        require(QTest::qWaitFor([&] { return !wall->property("moving").toBool(); }, 5000));
        require(wall->property("motionAdmissionBuffer").toReal() == idleBuffer);
        QObject::disconnect(observeMotion);
        require(motionAdmissions > 0 && motionRetirements > 0);
        QObject::disconnect(observeRetirement);
        qInfo() << "Magazine flick motionAdmissions" << motionAdmissions
                << "motionRetirements" << motionRetirements;
        require(wall->property("retiredSlotsPerPass").toInt() == 4);
        jump(0);
        require(QTest::qWaitFor([&]{return settled(0);},5000));
        // Force a real skeleton to become ready before its card. After the
        // card presents, its placeholder must be released, not just hidden.
        require(wall->setProperty("holdFixtureCards",true));
        jump(250);
        QPointer<QQuickItem> heldSlot;
        QPointer<QQuickItem> heldCard;
        require(QTest::qWaitFor([&] {
            for (auto* slot : slotItems()) {
                if (slot->property("sourceIndex").toInt()!=250) continue;
                auto* skeleton = slot->findChild<QQuickItem*>("masonrySkeleton");
                auto* loader = slot->findChild<QQuickItem*>("masonryCast");
                if (!skeleton || !loader || !skeleton->property("item").value<QObject*>()
                    || !loader->property("item").value<QObject*>()) continue;
                heldSlot=slot;
                heldCard=qobject_cast<QQuickItem*>(loader->property("item").value<QObject*>());
                if (!heldCard || slot->property("cardReady").toBool()) return false;
                require(loader->opacity() == 0 && !loader->isEnabled());
                require(skeleton->isVisible() && skeleton->opacity() == 1);
                return true;
            }
            return false;
        },5000));
        require(wall->setProperty("holdFixtureCards",false));
        require(QTest::qWaitFor([&] {
            if (!heldSlot || !heldCard || !heldSlot->property("cardReady").toBool()) return false;
            auto* skeleton=heldSlot->findChild<QQuickItem*>("masonrySkeleton");
            return skeleton && !skeleton->property("active").toBool()
                && !skeleton->property("item").value<QObject*>();
        },5000));
        // Releasing the skeleton must not rebuild the already presented card.
        require(heldCard && heldSlot);
        // Hold a nested card incubation across a distant jump. The old
        // context stays alive, invisible and excluded from viewport lookup
        // until its completion; no additional slot can replace it early.
        require(wall->setProperty("holdFixtureCards",true));
        require(heldSlot->property("retirementProtected").toBool());
        jump(0);
        require(heldSlot && heldCard && heldSlot->property("retiring").toBool());
        require(!heldSlot->isVisible() && !heldSlot->isEnabled());
        require(layout->windowIndexForSource(250) < 0);
        QTest::qWait(100);
        require(heldSlot && heldCard);
        require(wall->setProperty("holdFixtureCards",false));
        require(QTest::qWaitFor([&]{return !heldSlot && !heldCard;},5000));
        require(QTest::qWaitFor([&]{return settled(0);},5000));
        // Exercise rapid crossings before admission has settled.
        for(const int index:{350,0,470,5,460,0}) jump(index);
        require(QTest::qWaitFor([&]{return settled(0);},5000));
        wall->setVisible(false);
        require(QTest::qWaitFor([&]{return layout->count()==0&&slotItems().isEmpty();},5000));
        wall->setVisible(true);
        jump(0);
        require(QTest::qWaitFor([&]{return settled(0);},5000));
        window->setWidth(590);
        require(QTest::qWaitFor([&]{return wall->property("columns").toInt()==1
            && !wall->property("resizeInProgress").toBool() && settled(0);},5000));
        require(source->reconcile(sourceRows(200,"replacement:")));
        jump(0);
        require(QTest::qWaitFor([&]{return settled(0)
            && layout->geometryAt(0).value("stableKey").toString()=="replacement:0";},5000));
        for(auto* slot:slotItems())
            require(slot->property("stableKey").toString().startsWith("replacement:"));
        QPointer<QQuickItem> retainedPrefix;
        for (auto* slot : slotItems())
            if (slot->property("stableKey").toString() == "replacement:0") retainedPrefix = slot;
        require(!retainedPrefix.isNull());
        QVariant appended;
        require(QMetaObject::invokeMethod(wall, "appendFixtureContinuation", Q_RETURN_ARG(QVariant, appended)));
        require(appended.toBool() && source->count() == 202);
        require(QTest::qWaitFor([&]{return settled(0) && layout->geometryAt(201).value("stableKey").toString()=="replacement:201";},5000));
        require(!retainedPrefix.isNull() && slotItems().contains(retainedPrefix.data()));
        qInfo() << "QML/native continuation: 2 appended rows, retained prefix slot";
        wall->setVisible(false);
        require(QTest::qWaitFor([&]{return layout->count()==0&&slotItems().isEmpty();},5000));
        controller->insert("shuttingDown",true);
        object.reset();
        QCoreApplication::sendPostedEvents(nullptr,QEvent::DeferredDelete);
        engine.collectGarbage();
        QCoreApplication::sendPostedEvents(nullptr,QEvent::DeferredDelete);
        std::sort(latencies.begin(),latencies.end());
        qInfo()<<"Magazine 500 rows, settled jumps"<<latencies.size()
               <<"medianReadyMs"<<latencies.at(latencies.size()/2)
               <<"maxReadyMs"<<latencies.back()<<"maxSlots"<<maxSlots;
        require(maxSlots<70);
    }
    require(lifecycleWarnings.load(std::memory_order_relaxed)==0);
    qInstallMessageHandler(previousHandler);
    return 0;
}
