#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QTimer>
#include <QMetaProperty>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <memory>
#include <QVariantMap>
#include <QVariantList>

#include <cassert>

#include "presentation_bridge.hpp"

namespace {
[[nodiscard]] QVariantMap castRow(const QString& id, const QString& quoteId = {})
{
    QVariantMap row{
        {QStringLiteral("castId"), id},
        {QStringLiteral("text"), QStringLiteral("Cached local cast")},
        {QStringLiteral("likeCount"), 0},
    };
    if (!quoteId.isEmpty()) {
        row.insert(QStringLiteral("embeds"), QVariantList{
            QVariantMap{{QStringLiteral("kind"), QStringLiteral("cast-reference")},
                        {QStringLiteral("castId"), quoteId}},
        });
    }
    return row;
}
}

int main(int argc, char** argv)
{
    QCoreApplication app{argc, argv};
    PresentationBridge bridge{};
    const QMetaObject* meta = bridge.metaObject();
    const int rowsProperty = meta->indexOfProperty("rows");
    assert(rowsProperty >= 0);
    assert(meta->property(rowsProperty).notifySignal().name() == "rowsChanged");
    int rowSignals{};
    int stateSignals{};
    QObject::connect(&bridge, &PresentationBridge::rowsChanged, &bridge, [&] { ++rowSignals; });
    QObject::connect(&bridge, &PresentationBridge::stateChanged, &bridge, [&] { ++stateSignals; });

    // This is a real QML property binding, not a source-pattern assertion:
    // unrelated bridge state must not re-evaluate a potentially huge rows list.
    QQmlEngine engine{};
    engine.rootContext()->setContextProperty(QStringLiteral("bridge"), &bridge);
    QQmlComponent component{&engine};
    component.setData(R"QML(
import QtQml
QtObject {
    property var feedRows: bridge.rows
    property int rowBindingUpdates: 0
    onFeedRowsChanged: rowBindingUpdates += 1
}
)QML", QUrl{});
    assert(component.isReady());
    std::unique_ptr<QObject> binding{component.create()};
    assert(binding);

    // Actual QML bindings must use injected route keys rather than a vendor
    // name. Switching the read route updates this binding without invalidating
    // any feed rows or modifying authentication.
    QQmlComponent networkChoice{&engine};
    networkChoice.setData(R"QML(
import QtQml
QtObject {
    property bool independent: bridge.preferredNetwork === bridge.independentNetworkKey
    property bool hosted: bridge.preferredNetwork === bridge.hostedNetworkKey
}
)QML", QUrl{});
    assert(networkChoice.isReady());
    std::unique_ptr<QObject> choice{networkChoice.create()};
    assert(choice);
    assert(choice->property("independent").toBool());
    assert(!choice->property("hosted").toBool());
    assert(bridge.setPreferredNetwork(bridge.hostedNetworkKey()));
    assert(!choice->property("independent").toBool());
    assert(choice->property("hosted").toBool());
    assert(!bridge.setPreferredNetwork(QStringLiteral("unregistered-provider")));
    assert(choice->property("hosted").toBool());
    assert(bridge.setPreferredNetwork(bridge.independentNetworkKey()));
    assert(choice->property("independent").toBool());
    assert(rowSignals == 0);

    bridge.applyAuthenticationState(true, QStringLiteral("authenticated"), 42,
        QStringLiteral("viewer"), QStringLiteral("Viewer"), {}, {}, {}, {});
    const int afterAuthentication = rowSignals;
    assert(afterAuthentication == 1); // New principal invalidates the visible projection.
    const int initialBindings = binding->property("rowBindingUpdates").toInt();
    QVariantList initial{};
    constexpr int largeTimeline = 2048;
    initial.reserve(largeTimeline);
    for (int index = 0; index < largeTimeline; ++index) {
        initial.push_back(castRow(QStringLiteral("0xrow-%1").arg(index),
            index == 0 ? QStringLiteral("0xquoted") : QString{}));
    }
    bridge.applyList(QStringLiteral("feed"), QStringLiteral("trending"),
        initial, QStringLiteral("next-page"), {}, {}, {}, false, false, false, false);
    assert(bridge.rows().size() == largeTimeline);
    assert(rowSignals == afterAuthentication + 1);
    assert(binding->property("rowBindingUpdates").toInt() == initialBindings + 1);

    // Repeated status and detail events must not replay/re-diff 2048 rows.
    const int afterInitial = binding->property("rowBindingUpdates").toInt();
    for (int i = 0; i < 32; ++i) {
        bridge.applyLookupState(QStringLiteral("Still reading"), {}, {}, true, false, false);
        bridge.applyNetworkReachability(true, true);
        bridge.applyDetail(QStringLiteral("cast"),
            QVariantMap{{QStringLiteral("castId"), QStringLiteral("0xother")}},
            {}, {}, {}, false, false, false);
    }
    // A late Cast detail from a hidden view is discarded instead of
    // switching navigation away from the active feed.
    assert(stateSignals >= 64);
    assert(bridge.activeView() == QStringLiteral("feed"));
    assert(rowSignals == afterAuthentication + 1);
    assert(binding->property("rowBindingUpdates").toInt() == afterInitial);

    // In-place busy cached snapshots do not invalidate stable delegates.
    // A detail surface has another identity: restore the original feed before
    // testing an in-place busy snapshot.
    bridge.applyList(QStringLiteral("feed"), QStringLiteral("trending"),
        initial, QStringLiteral("next-page"), {}, {}, {}, false, false, false, false);
    const int afterRestore = rowSignals;
    bridge.applyList(QStringLiteral("feed"), QStringLiteral("trending"),
        {}, {}, QStringLiteral("Refreshing"), {}, {}, true, false, false, false);
    assert(rowSignals == afterRestore);
    assert(bridge.rows().size() == largeTimeline);

    // Exact cast hydration must update the feed binding only when a cast
    // references the completed preview. Repeated identical evidence is inert.
    bridge.applyReferencedCastPreview(QStringLiteral("0xunrelated"),
        QVariantMap{{QStringLiteral("text"), QStringLiteral("Ignore")}});
    assert(rowSignals == afterRestore);
    bridge.applyReferencedCastPreview(QStringLiteral("0xquoted"),
        QVariantMap{{QStringLiteral("text"), QStringLiteral("Quoted root")},
                    {QStringLiteral("likedByMe"), true},
                    {QStringLiteral("recastedByMe"), true},
                    {QStringLiteral("followingKnown"), true}});
    assert(rowSignals == afterRestore + 1);
    assert(bridge.rows().first().toMap().value(QStringLiteral("_referencedRevision"))
        .toString().startsWith(QStringLiteral("reference:")));

    bridge.applyViewerReactionDelta(QVariantList{
        QVariantMap{{QStringLiteral("castId"), QStringLiteral("0xrow-0")},
                    {QStringLiteral("liked"), true}},
    });
    assert(rowSignals == afterRestore + 2);
    assert(bridge.rows().first().toMap().value(QStringLiteral("likedByMe")).toBool());
    bridge.applyViewerReactionDelta(QVariantList{
        QVariantMap{{QStringLiteral("castId"), QStringLiteral("0xrow-0")},
                    {QStringLiteral("liked"), true}},
    });
    assert(rowSignals == afterRestore + 2);

    bridge.applyList(QStringLiteral("feed"), QStringLiteral("trending"),
        QVariantList{castRow(QStringLiteral("0xnew-page"))},
        {}, {}, {}, {}, false, false, false, true);
    assert(rowSignals == afterRestore + 3);
    assert(bridge.rows().size() == largeTimeline + 1);
    assert(bridge.rows().last().toMap().value(QStringLiteral("castId")).toString()
        == QStringLiteral("0xnew-page"));
    assert(bridge.rows().first().toMap().value(QStringLiteral("likedByMe")).toBool());

    const int afterPagination = rowSignals;
    bridge.applyWriteState(QStringLiteral("checking"), true, {}, {});
    assert(rowSignals == afterPagination); // Write progress is not a feed delta.

    bridge.applyAuthenticationState(true, QStringLiteral("authenticated"), 42,
        QStringLiteral("viewer"), QStringLiteral("Viewer"), {}, {}, {}, {});
    bridge.applyWriteState(QStringLiteral("queued"), false, {}, {},
        QVariantMap{{QStringLiteral("operationKind"), QStringLiteral("publish-cast")},
                    {QStringLiteral("castId"), QStringLiteral("0xoptimistic")},
                    {QStringLiteral("text"), QStringLiteral("Local outgoing cast")}});
    // Provider-ranked discovery must not pin an unconfirmed local write.
    assert(rowSignals == afterPagination);
    assert(bridge.rows().size() == largeTimeline + 1);
    assert(bridge.rows().first().toMap().value(QStringLiteral("castId"))
        == QStringLiteral("0xrow-0"));

    // A principal change invalidates the entire active projection. A fresh
    // provider publication must not inherit the previous viewer's evidence.
    bridge.applyAuthenticationState(true, QStringLiteral("authenticated"), 43,
        QStringLiteral("other"), QStringLiteral("Other"), {}, {}, {}, {});
    assert(rowSignals == afterPagination + 1);
    assert(bridge.rows().isEmpty());
    assert(bridge.activeView() == QStringLiteral("feed"));
    bridge.applyList(QStringLiteral("feed"), QStringLiteral("trending"),
        initial, QStringLiteral("next-page"), {}, {}, {}, false, false, false, false);
    assert(rowSignals == afterPagination + 2);
    assert(bridge.rows().size() == largeTimeline);
    assert(bridge.rows().first().toMap().value(QStringLiteral("castId"))
        == QStringLiteral("0xrow-0"));
    const auto cleanRow = bridge.rows().first().toMap();
    assert(!cleanRow.contains(QStringLiteral("likedByMe")));
    const auto cleanQuote = cleanRow.value(QStringLiteral("embeds")).toList()
        .first().toMap();
    assert(!cleanQuote.contains(QStringLiteral("likedByMe")));
    assert(!cleanQuote.contains(QStringLiteral("recastedByMe")));
    assert(!cleanQuote.contains(QStringLiteral("followingKnown")));
    assert(cleanQuote.value(QStringLiteral("text")) == QStringLiteral("Quoted root"));
    // The old account's known-positive dedup cache must not suppress a
    // genuine same-value positive arriving for the new viewer.
    bridge.applyViewerReactionDelta(QVariantList{
        QVariantMap{{QStringLiteral("castId"), QStringLiteral("0xrow-0")},
                    {QStringLiteral("liked"), true}},
    });
    assert(rowSignals == afterPagination + 3);
    assert(bridge.rows().first().toMap().value(QStringLiteral("likedByMe")).toBool());

    // Burst of background context hydrations: publish one QML update for
    // 24 targets, preserve arrival order for repeated evidence, reject stale
    // epochs and leave nonmatching rows unchanged.
    {
        PresentationBridge batched;
        QVariantList feed;
        for (int i = 0; i < 2048; ++i)
            feed.append(castRow(QStringLiteral("0xfeed-%1").arg(i),
                QStringLiteral("0xquote-%1").arg(i % 24)));
        batched.applyList(QStringLiteral("feed"), QStringLiteral("trending"),
            feed, {}, {}, {}, {}, false, false, false, false);
        int publications = 0;
        int statePublications = 0;
        QObject::connect(&batched, &PresentationBridge::rowsChanged, &batched, [&] { ++publications; });
        QObject::connect(&batched, &PresentationBridge::stateChanged, &batched, [&] { ++statePublications; });
        bool current = true;
        QElapsedTimer clock;
        clock.start();
        for (int i = 0; i < 24; ++i)
            batched.queueReferencedCastPreview(QStringLiteral("0xquote-%1").arg(i),
                {{QStringLiteral("text"), QString::number(i)}}, [&] { return current; });
        assert(publications == 0);
        QEventLoop loop;
        // Each batch has its own deadline; a timeout left over from the
        // preceding batch must not interrupt the next event-loop invocation.
        QTimer deadline;
        deadline.setSingleShot(true);
        QObject::connect(&deadline, &QTimer::timeout, &loop, &QEventLoop::quit);
        QObject::connect(&batched, &PresentationBridge::rowsChanged, &loop, &QEventLoop::quit);
        deadline.start(5000);
        loop.exec();
        deadline.stop();
        assert(publications == 1 && statePublications == 0);
        for (int i = 0; i < feed.size(); ++i) {
            const auto quote = batched.rows().at(i).toMap().value(QStringLiteral("embeds")).toList().front().toMap();
            assert(quote.value(QStringLiteral("text")).toString() == QString::number(i % 24));
        }
        qInfo("24 reference updates / 2048 rows: one publication in %.3f ms including timer", clock.nsecsElapsed()/1e6);
        batched.queueReferencedCastPreview(QStringLiteral("0xquote-0"),
            {{QStringLiteral("text"), QStringLiteral("stale")}}, [&] { return current; });
        current = false;
        batched.queueReferencedCastPreview(QStringLiteral("0xquote-1"),
            {{QStringLiteral("text"), QStringLiteral("fresh")}, {QStringLiteral("likeCount"), 3}}, [] { return true; });
        batched.queueReferencedCastPreview(QStringLiteral("0xquote-1"),
            {{QStringLiteral("text"), QStringLiteral("newer")}}, [] { return true; });
        deadline.start(5000);
        loop.exec(); // rowsChanged exits the second batch.
        deadline.stop();
        assert(publications == 2 && statePublications == 0);
        const auto rows = batched.rows();
        assert(rows.at(0).toMap().value(QStringLiteral("embeds")).toList().front().toMap()
            .value(QStringLiteral("text")).toString() == QStringLiteral("0"));
        const auto newest = rows.at(1).toMap().value(QStringLiteral("embeds")).toList().front().toMap();
        assert(newest.value(QStringLiteral("text")).toString() == QStringLiteral("newer"));
        assert(newest.value(QStringLiteral("likeCount")).toInt() == 3);

        // The previous revision string included only embed count, not
        // the actual media or viewer evidence. Same-count updates must
        // invalidate the affected delegate exactly once.
        const auto firstRevision = [&] {
            return batched.rows().at(1).toMap().value(QStringLiteral("_referencedRevision")).toString();
        };
        const auto unchangedRevision = batched.rows().first().toMap()
            .value(QStringLiteral("_referencedRevision")).toString();
        const auto mediaEvidence = [](const QString& url) {
            return QVariantMap{{"text", "newer"}, {"embeds", QVariantList{
                QVariantMap{{"kind", "image"}, {"url", url}}}}};
        };
        const auto firstMedia = mediaEvidence(QStringLiteral("https://example.invalid/a.png"));
        const auto secondMedia = mediaEvidence(QStringLiteral("https://example.invalid/b.png"));
        batched.applyReferencedCastPreview(QStringLiteral("0xquote-1"), firstMedia);
        const auto revisionA = firstRevision();
        batched.applyReferencedCastPreview(QStringLiteral("0xquote-1"), secondMedia);
        const auto revisionB = firstRevision();
        assert(revisionA != revisionB);
        assert(batched.rows().first().toMap().value(QStringLiteral("_referencedRevision")).toString()
            == unchangedRevision);
        const int beforeDuplicate = publications;
        batched.applyReferencedCastPreview(QStringLiteral("0xquote-1"), secondMedia);
        assert(publications == beforeDuplicate && firstRevision() == revisionB);

        // A true detail change must still notify its existing QML bindings.
        // Feed-only publications must not emit that broad state notification.
        batched.openCast(QStringLiteral("0xdetail"));
        auto detail = castRow(QStringLiteral("0xdetail"), QStringLiteral("0xdetail-quote"));
        detail.insert(QStringLiteral("threadReplies"), QVariantList{
            castRow(QStringLiteral("0xreply"), QStringLiteral("0xreply-quote"))});
        batched.applyDetail(QStringLiteral("cast"), detail,
            {}, {}, {}, false, false, false);
        const int beforeDetailState = statePublications;
        const int beforeDetailRows = publications;
        batched.applyReferencedCastPreview(QStringLiteral("0xdetail-quote"),
            {{QStringLiteral("text"), QStringLiteral("Detail quote")}});
        assert(statePublications == beforeDetailState + 1);
        assert(publications == beforeDetailRows);
        assert(batched.detail().value(QStringLiteral("embeds")).toList().first().toMap()
            .value(QStringLiteral("text")).toString() == QStringLiteral("Detail quote"));
        const auto replyRevision = [&] {
            return batched.detail().value(QStringLiteral("threadReplies")).toList().first().toMap()
                .value(QStringLiteral("_referencedRevision")).toString();
        };
        const auto rootRevision = batched.detail().value(QStringLiteral("_referencedRevision")).toString();
        batched.applyReferencedCastPreview(QStringLiteral("0xreply-quote"), firstMedia);
        const auto replyA = replyRevision();
        batched.applyReferencedCastPreview(QStringLiteral("0xreply-quote"), secondMedia);
        const auto replyB = replyRevision();
        assert(!replyA.isEmpty() && replyA != replyB);
        assert(batched.detail().value(QStringLiteral("_referencedRevision")).toString() == rootRevision);
        const int beforeReplyDuplicate = statePublications;
        batched.applyReferencedCastPreview(QStringLiteral("0xreply-quote"), secondMedia);
        assert(statePublications == beforeReplyDuplicate && replyRevision() == replyB);
        assert(publications == beforeDetailRows);
    }

    const int beforeProfile = rowSignals;
    bridge.openProfileFid(77);
    assert(rowSignals == beforeProfile + 1);
    assert(bridge.rows().isEmpty());

    // Profile snapshots and their cached projections are principal-scoped.
    // Reopening the same subject after account switch requires a fresh read.
    PresentationBridge profileCache{};
    profileCache.applyAuthenticationState(true, QStringLiteral("authenticated"), 42,
        QStringLiteral("viewer"), QStringLiteral("Viewer"), {}, {}, {}, {});
    profileCache.openProfileFid(77);
    profileCache.applyList(QStringLiteral("profile"), QStringLiteral("user-posts"),
        QVariantList{QVariantMap{
            {QStringLiteral("castId"), QStringLiteral("0xcached-profile")},
            {QStringLiteral("text"), QStringLiteral("Public profile cast")},
            {QStringLiteral("likedByMe"), true},
            {QStringLiteral("followingByMe"), true},
            {QStringLiteral("followingKnown"), true},
            {QStringLiteral("threadReplies"), QVariantList{QVariantMap{
                {QStringLiteral("castId"), QStringLiteral("0xcached-reply")},
                {QStringLiteral("recastedByMe"), true},
            }}},
        }}, {}, {}, {}, {}, false, false, false, false);
    profileCache.applyAuthenticationState(true, QStringLiteral("authenticated"), 43,
        QStringLiteral("another"), QStringLiteral("Another"), {}, {}, {}, {});
    assert(profileCache.rows().isEmpty());
    profileCache.openProfileFid(77);
    assert(profileCache.rows().isEmpty());
    profileCache.applyList(QStringLiteral("profile"), QStringLiteral("user-posts"),
        QVariantList{QVariantMap{
            {QStringLiteral("castId"), QStringLiteral("0xcached-profile")},
            {QStringLiteral("text"), QStringLiteral("Public profile cast")},
            {QStringLiteral("threadReplies"), QVariantList{QVariantMap{
                {QStringLiteral("castId"), QStringLiteral("0xcached-reply")},
            }}},
        }}, {}, {}, {}, {}, false, false, false, false);
    assert(profileCache.rows().size() == 1);
    const auto restored = profileCache.rows().front().toMap();
    assert(restored.value(QStringLiteral("text"))
        == QStringLiteral("Public profile cast"));
    assert(!restored.contains(QStringLiteral("likedByMe")));
    assert(!restored.contains(QStringLiteral("followingByMe")));
    assert(!restored.contains(QStringLiteral("followingKnown")));
    assert(!restored.value(QStringLiteral("threadReplies")).toList().front()
        .toMap().contains(QStringLiteral("recastedByMe")));

    // Browser-disabled, offline-only cached feed pagination is a separate
    // user demand. It must never send the saved network provider cursor as a
    // fabricated local offset, and must never replace existing stable rows.
    PresentationBridge windowed{};
    QVariantList firstWindow{};
    for (int index = 0; index < 64; ++index)
        firstWindow.push_back(castRow(QStringLiteral("0xlocal-%1").arg(index)));
    windowed.applyList(QStringLiteral("feed"), QStringLiteral("trending"),
        firstWindow, QStringLiteral("remote-cursor"), {},
        {}, {}, false, true, true, false);
    windowed.applyLocalFeedWindowProgress(true, 64);
    assert(windowed.cachedFeedHasMore() && windowed.hasMore());
    windowed.applyNetworkReachability(true, false);
    assert(windowed.isOffline());

    int localRequests{};
    int remoteRequests{};
    qulonglong requestedOffset{};
    qulonglong requestedLimit{};
    QString requestedFeed{};
    QObject::connect(&windowed, &PresentationBridge::localFeedWindowRequested,
        &windowed, [&](const QString& feed, qulonglong, const QString&,
                       qulonglong offset, qulonglong limit) {
            ++localRequests;
            requestedFeed = feed;
            requestedOffset = offset;
            requestedLimit = limit;
        });
    QObject::connect(&windowed, &PresentationBridge::feedRequested,
        &windowed, [&](const QString&, qulonglong, const QString&,
                       const QString&, bool) { ++remoteRequests; });
    windowed.loadMore();
    assert(localRequests == 1 && remoteRequests == 0);
    assert(requestedFeed == QStringLiteral("trending"));
    assert(requestedOffset == 64 && requestedLimit == 64);
    assert(windowed.isBusy());
    windowed.loadMore(); // Duplicate demand is not admitted.
    assert(localRequests == 1);

    QVariantList secondWindow{};
    for (int index = 64; index < 128; ++index)
        secondWindow.push_back(castRow(QStringLiteral("0xlocal-%1").arg(index)));
    windowed.applyList(QStringLiteral("feed"), QStringLiteral("trending"),
        secondWindow, QStringLiteral("remote-cursor"), {},
        {}, {}, false, true, true, true);
    windowed.applyLocalFeedWindowProgress(true, 128);
    assert(windowed.rows().size() == 128);
    assert(windowed.rows().first().toMap().value(QStringLiteral("castId"))
        == QStringLiteral("0xlocal-0"));
    assert(windowed.rows().last().toMap().value(QStringLiteral("castId"))
        == QStringLiteral("0xlocal-127"));
    windowed.loadMore();
    assert(localRequests == 2 && remoteRequests == 0);
    assert(requestedOffset == 128);

    // A failed disk read leaves the same 128 visible rows and a retryable
    // local continuation, even when the provider remains offline.
    windowed.applyLocalFeedWindowFailure(QStringLiteral("Local storage busy"));
    assert(!windowed.isBusy() && windowed.cachedFeedHasMore());
    assert(windowed.rows().size() == 128);
    windowed.loadMore();
    assert(localRequests == 3 && requestedOffset == 128);
    windowed.applyList(QStringLiteral("feed"), QStringLiteral("trending"),
        {}, QStringLiteral("remote-cursor"), {}, {}, {}, false, true, true, true);
    windowed.applyLocalFeedWindowProgress(false, 128);
    assert(windowed.hasMore() && !windowed.cachedFeedHasMore());
    // The remote cursor is now the only remaining continuation. Offline means
    // loadMore must not route it until connectivity returns.
    windowed.loadMore();
    assert(remoteRequests == 0);
    windowed.applyNetworkReachability(true, true);
    windowed.applyLookupState({}, {}, {}, false, false, false);
    windowed.loadMore();
    assert(remoteRequests == 1 && localRequests == 3);

    // A failed same-surface refresh must never replace 130 already-visible
    // hydrated rows with the newly bounded 64-row cached snapshot.
    PresentationBridge retained{};
    QVariantList expanded{};
    for (int index = 0; index < 130; ++index) {
        expanded.push_back(castRow(QStringLiteral("0xretained-%1").arg(index)));
    }
    retained.applyList(QStringLiteral("feed"), QStringLiteral("trending"),
        expanded, QStringLiteral("existing-provider-next"), {}, {}, {},
        false, false, false, false);
    int retainedRowNotifications{};
    QObject::connect(&retained, &PresentationBridge::rowsChanged,
        &retained, [&] { ++retainedRowNotifications; });
    const QVariantList first64 = expanded.mid(0, 64);
    retained.applyList(QStringLiteral("feed"), QStringLiteral("trending"),
        first64, QStringLiteral("existing-provider-next"), {}, {}, {},
        true, true, false, false);
    assert(retained.rows().size() == 130 && retainedRowNotifications == 0);
    retained.applyList(QStringLiteral("feed"), QStringLiteral("trending"),
        first64, QStringLiteral("existing-provider-next"), {},
        QStringLiteral("Provider unavailable"), {}, false, true, true, false);
    retained.applyLocalFeedWindowProgress(true, 64);
    assert(retained.rows().size() == 130 && retainedRowNotifications == 0);
    assert(retained.hasMore() && retained.cachedFeedHasMore());
    retained.applyNetworkReachability(true, false);
    qulonglong resumedOffset{};
    QObject::connect(&retained, &PresentationBridge::localFeedWindowRequested,
        &retained, [&](const QString&, qulonglong, const QString&,
                       qulonglong offset, qulonglong) { resumedOffset = offset; });
    retained.loadMore();
    // Never infer SQLite offsets from displayed rows: optimistic/filtered
    // entries make that count unreliable. Stable-ID merging deduplicates any
    // cached rows re-read after a failed same-surface refresh.
    assert(resumedOffset == 64U);
    assert(retained.rows().first().toMap().value(QStringLiteral("castId"))
        == QStringLiteral("0xretained-0"));

    // Changing feed surface invalidates the old local position before the
    // new cached snapshot arrives; it cannot leak into another selector.
    windowed.applyRuntimeState(true);
    windowed.selectFeed(QStringLiteral("recent"));
    assert(windowed.activeFeed() == QStringLiteral("recent"));
    assert(!windowed.cachedFeedHasMore());
    return 0;
}
