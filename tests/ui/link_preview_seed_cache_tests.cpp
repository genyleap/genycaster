#include "../../ui/app/network/link_preview.hpp"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <memory>
#include <QSignalSpy>
#include <QStringList>
#include <QVariantMap>
#include <vector>
#include <algorithm>
#include <source_location>

namespace {
void require(bool value, std::source_location where = std::source_location::current())
{
    if (!value) qFatal("Link seed contract failed at line %u", where.line());
}
}

int main(int argc, char** argv)
{
    QCoreApplication app{argc, argv};
    LinkPreviewResolver resolver{true};
    QSignalSpy revisions{&resolver, &LinkPreviewResolver::revisionChanged};
    QSignalSpy completions{&resolver, &LinkPreviewResolver::previewReady};
    const auto github = QStringLiteral("https://github.com/genyleap/genycaster#readme");
    const auto seed = resolver.previewFor(github);
    require(seed.value(QStringLiteral("providerKind")).toString() == QStringLiteral("github"));
    require(seed.value(QStringLiteral("title")).toString() == QStringLiteral("genyleap/genycaster"));
    require(seed == resolver.previewFor(QStringLiteral("https://github.com/genyleap/genycaster")));
    require(seed == resolver.previewFor(github));
    require(resolver.previewFor(QStringLiteral("http://127.0.0.1/private")).isEmpty());
    require(resolver.previewFor(QStringLiteral("http://127.0.0.1/private")).isEmpty());
    const auto longUrl = QStringLiteral("https://example.invalid/") + QString(3000, QLatin1Char('a'));
    require(resolver.previewFor(longUrl) == resolver.previewFor(longUrl));

    QStringList urls;
    for (int i = 0; i < 512; ++i)
        urls.append(QStringLiteral("https://example.invalid/artwork-%1?q=one#part").arg(i));
    std::vector<QVariantMap> expected;
    expected.reserve(512);
    QElapsedTimer clock;
    clock.start();
    for (const auto& url : urls) expected.push_back(resolver.previewFor(url));
    const double cold = clock.nsecsElapsed() / 1e6;
    std::vector<double> warm;
    for (int repeat = 0; repeat < 40; ++repeat) {
        clock.restart();
        for (const auto& url : urls) {
            const auto actual = resolver.previewFor(url);
            require(!actual.isEmpty());
        }
        warm.push_back(clock.nsecsElapsed() / 1e6);
    }
    std::sort(warm.begin(), warm.end());
    for (int i = 0; i < urls.size(); ++i)
        require(resolver.previewFor(urls.at(i)) == expected.at(static_cast<std::size_t>(i)));
    for (int i = 0; i < 1500; ++i)
        require(!resolver.previewFor(QStringLiteral("https://example.invalid/other-%1").arg(i)).isEmpty());
    require(resolver.previewFor(github) == seed);
    require(resolver.previewFor(urls.front()) == expected.front());
    // A new page must classify only its new/changed Casts. Reactions,
    // counts and unrelated metadata do not form classification evidence.
    QVariantList rows;
    for (int i = 0; i < 280; ++i) {
        const QVariantMap row{
            {QStringLiteral("castId"), QString::number(i)},
            {QStringLiteral("text"), QStringLiteral("Ordinary cast")},
            {QStringLiteral("isReply"), false},
            {QStringLiteral("embeds"), QVariantList{QVariantMap{
                {QStringLiteral("kind"), QStringLiteral("url")},
                {QStringLiteral("url"), urls.at(i)}}}}};
        rows.append(row);
    }
    const auto coldDecisions = resolver.collectibleDecisionsFor(rows, true);
    require(std::all_of(coldDecisions.cbegin(), coldDecisions.cend(),
                        [](const auto& v){return v.toInt() == -1;}));
    for (int i = 0; i < 240; ++i)
        resolver.rememberCollectibleDecision(rows.at(i).toMap(), true, i % 7 == 0);
    auto changed = rows.at(3).toMap();
    changed.insert(QStringLiteral("likeCount"), 99);
    rows[3] = changed;
    changed = rows.at(4).toMap();
    changed.insert(QStringLiteral("text"), QStringLiteral("New original painting"));
    rows[4] = changed;
    changed = rows.at(5).toMap();
    changed.insert(QStringLiteral("embeds"), QVariantList{QVariantMap{
        {QStringLiteral("kind"), QStringLiteral("image")},
        {QStringLiteral("url"), urls.at(5)}}});
    rows[5] = changed;
    clock.restart();
    auto decisions = resolver.collectibleDecisionsFor(rows, true);
    const double lookupMs = clock.nsecsElapsed()/1e6;
    require(decisions.size() == rows.size());
    require(decisions.at(3).toInt() == 0 && decisions.at(4).toInt() == -1
        && decisions.at(5).toInt() == -1);
    require(std::count_if(decisions.cbegin(), decisions.cend(),
                         [](const auto& v){return v.toInt() == -1;}) == 42);
    const auto otherScope = resolver.collectibleDecisionsFor(rows, false);
    require(std::all_of(otherScope.cbegin(), otherScope.cend(),
                        [](const auto& v){return v.toInt() == -1;}));
    qInfo("Collectible memo: 238 warm decisions / 280 rows, native validation %.3f ms", lookupMs);
    // Exercise the actual QML predicate and native cache together. Use a
    // distinct identity namespace so no decisions from the native unit test
    // can accidentally warm the first production projection.
    if (argc > 1) {
        QFile file{QString::fromLocal8Bit(argv[1])};
        require(file.open(QIODevice::ReadOnly));
        const auto source = QString::fromUtf8(file.readAll());
        const auto start = source.indexOf(QStringLiteral("    function embedUrl("));
        const auto end = source.indexOf(QStringLiteral("    function incrementFilterPrefetchPages("), start);
        const auto filterStart = source.indexOf(QStringLiteral("    function rowMatchesAppFilter("));
        const auto filterEnd = source.indexOf(QStringLiteral("    function rowKey("), filterStart);
        require(start >= 0 && end > start && filterStart >= 0 && filterEnd > filterStart);
        auto functions = source.mid(start, end-start) + source.mid(filterStart, filterEnd-filterStart);
        functions.replace(QStringLiteral("function hasCollectible(data, previewCache) {"),
                          QStringLiteral("function hasCollectible(data, previewCache) { ++root.classificationCalls;"));
        QVariantList nativeRows;
        for (int i = 0; i < 280; ++i) {
            nativeRows.append(QVariantMap{
                {QStringLiteral("castId"), QStringLiteral("qml-%1").arg(i)},
                {QStringLiteral("text"), i%7==0 ? QStringLiteral("NFT artwork") : QStringLiteral("Ordinary post")},
                {QStringLiteral("embeds"), QVariantList{QVariantMap{
                    {QStringLiteral("kind"), QStringLiteral("url")},
                    {QStringLiteral("url"), urls.at(i)}}}}});
        }
        QQmlEngine engine;
        engine.rootContext()->setContextProperty(QStringLiteral("linkPreviewResolver"), &resolver);
        engine.rootContext()->setContextProperty(QStringLiteral("nativeRows"), nativeRows);
        QQmlComponent component{&engine};
        const QString qml = QStringLiteral(R"QML(
import QtQml
QtObject {
    id: root
    property var rows: nativeRows
    property bool socialMode: false
    property bool topicFilterActive: false
    property string presentationMode: "visuals"
    property string activeFeed: "following"
    property string signerFilterMode: "all"
    property string appFilterMode: "all"
    property string selectedSignerKey: ""
    property string selectedAppFid: ""
    property int classificationCalls: 0
    readonly property var staticMediaFamilies: new Map()
    property QtObject classifier: QtObject {
        id: mediaClassifier
        function classify(embed, metadata) { return {family: "web"} }
    }
    function scan() { return sourceRows().map(r=>r.payload.castId).join(",") }
%1
}
)QML").arg(functions);
        component.setData(qml.toUtf8(), QUrl{});
        if (component.isError()) qWarning().noquote() << component.errorString();
        require(component.isReady());
        std::unique_ptr<QObject> object{component.create()};
        require(bool(object));
        QVariant first, second;
        clock.restart();
        require(QMetaObject::invokeMethod(object.get(), "scan", Q_RETURN_ARG(QVariant, first)));
        const double firstMs = clock.nsecsElapsed()/1e6;
        require(object->property("classificationCalls").toInt() == 280);
        clock.restart();
        require(QMetaObject::invokeMethod(object.get(), "scan", Q_RETURN_ARG(QVariant, second)));
        const double secondMs = clock.nsecsElapsed()/1e6;
        require(first == second && first.toString().split(QLatin1Char(',')).size() == 40);
        require(object->property("classificationCalls").toInt() == 280);
        qInfo("Production QML projection: 280 -> 0 classifier calls, cold %.3f ms / warm %.3f ms", firstMs, secondMs);
    }
    require(revisions.isEmpty() && completions.isEmpty() && resolver.revision() == 0);
    qInfo("Link preview 512 URLs: cold %.3f ms; warm median %.3f ms", cold, warm.at(20));
    return 0;
}
