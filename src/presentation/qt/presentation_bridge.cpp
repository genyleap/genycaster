#include "genycaster_deployment.hpp"
#include "presentation_bridge.hpp"

#include <QByteArray>
#include <QFile>
#include <QDateTime>
#include <QTimer>
#include <QElapsedTimer>
#include <QLoggingCategory>
#include <QClipboard>
#include <QJsonDocument>
#include <QInputMethodEvent>
#include <QQuickItem>
#include <QQuickWindow>
#include <QCoreApplication>
#include <QPointer>
#include <QGuiApplication>
#if defined(Q_OS_ANDROID)
#include <QJniObject>
#endif
#include <QHash>
#include <QDesktopServices>
#include <QList>
#include <QSettings>
#include <QScopedValueRollback>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QUrl>
#include <QUrlQuery>
#include <QRegularExpression>
#include <QtTranslation>
#include <QVariantList>
#include <QVariantMap>

#if defined(Q_OS_IOS)
extern "C" bool genycaster_ios_share_url(const char* url);
#endif

#include <algorithm>
#include <cmath>
#include <utility>

#if defined(Q_OS_WASM)
#include <emscripten/emscripten.h>
// A script-opened approval tab can otherwise remain an empty white page
// after Farcaster verifies a session in the browser. Keep an opener-held
// handle only for closing that tab; no tokens or session data cross it.
EM_JS(int, openGenycasterSetupApproval, (const char* destination, const char* identityIssuer), {
    try {
        const url = new URL(UTF8ToString(destination));
        const issuer = new URL(UTF8ToString(identityIssuer));
        if (url.protocol !== 'https:' || url.username || url.password ||
            (url.origin !== issuer.origin &&
             !['farcaster.xyz','warpcast.com'].includes(url.hostname)))
            return 0;
        const previous = window.__genycasterSetupApproval;
        if (previous && !previous.closed) previous.close();
        const tab = window.open(url.href, '_blank');
        if (!tab) return 0;
        try { tab.opener = null; } catch (_) {}
        window.__genycasterSetupApproval = tab;
        return 1;
    } catch (_) { return 0; }
});
EM_JS(void, closeGenycasterSetupApproval, (), {
    const tab = window.__genycasterSetupApproval;
    window.__genycasterSetupApproval = null;
    if (tab && !tab.closed) {
        try { tab.close(); } catch (_) {}
    }
});
#endif

import farcaster.application.configuration;

namespace {
// A web client is not an identity authority. Recognize complete hexadecimal
// path/query tokens, never a substring of a host, arbitrary text or a wallet
// transaction hash (32 bytes).
[[nodiscard]] QString castHashPrefix(const QString& candidate)
{
    static const QRegularExpression pattern{QStringLiteral("\\A0x[0-9a-f]{8,40}\\z"),
        QRegularExpression::CaseInsensitiveOption};
    return pattern.match(candidate).hasMatch() ? candidate.toLower() : QString{};
}

bool validRecoveryWordCount(const QString& phrase, const bool allowTwelve)
{
    int count{0};
    bool inWord{false};
    for (const QChar character : phrase) {
        if (character.isSpace()) {
            inWord = false;
        } else if (!inWord) {
            if (++count > 24) return false;
            inWord = true;
        }
    }
    return count == 24 || (allowTwelve && count == 12);
}

constexpr int kInitialSetupVersion = 4;
// Increment when the onboarding legal bundle materially changes so consent is
// requested again before account authentication.
constexpr int kLegalConsentVersion = 2;

struct ContextualReactionRule final {
    const char* icon;
    QStringList phrases;
    QStringList tokens;
};

[[nodiscard]] bool isTokenCharacter(const QChar character)
{
    return character.isLetterOrNumber() || character == QLatin1Char('_');
}

// A native-registry API may return "fid:<digits>" before the owner has
// registered a username. It is an identity locator, not a chosen handle.
// Apply this rule to session restoration as well as freshly decoded profiles.
[[nodiscard]] QString visibleProfileUsername(QString username)
{
    username = username.trimmed();
    if (username.size() > 4 && username.startsWith(QStringLiteral("fid:"), Qt::CaseInsensitive)) {
        const auto suffix = QStringView{username}.mid(4);
        if (std::ranges::all_of(suffix, [](const QChar ch) {
                return ch >= QLatin1Char('0') && ch <= QLatin1Char('9');
            })) {
            return {};
        }
    }
    return username;
}

[[nodiscard]] bool containsToken(const QString& text, const QString& token)
{
    qsizetype offset = 0;
    while ((offset = text.indexOf(token, offset, Qt::CaseInsensitive)) >= 0) {
        const qsizetype end = offset + token.size();
        const bool hasLeftBoundary = offset == 0 || !isTokenCharacter(text.at(offset - 1));
        const bool hasRightBoundary = end == text.size() || !isTokenCharacter(text.at(end));
        if (hasLeftBoundary && hasRightBoundary) {
            return true;
        }
        offset = end;
    }
    return false;
}

[[nodiscard]] QString resolveContextualReaction(const QString& text)
{
    static const QList<ContextualReactionRule> rules{
        {"brands/genyleap", {QStringLiteral("genyleap")}, {}},
        {"brands/geny", {}, {QStringLiteral("geny")}},
        {"quilibrium/quilibrium", {QStringLiteral("quilibrium")}, {}},
        {"quilibrium/qstore", {}, {QStringLiteral("qstore")}},
        {"quilibrium/qkms", {}, {QStringLiteral("qkms")}},
        {"quilibrium/qping", {}, {QStringLiteral("qping")}},
        {"quilibrium/quark", {}, {QStringLiteral("quark")}},
        {"brands/farcaster", {}, {QStringLiteral("farcaster"), QStringLiteral("fc"), QStringLiteral("warpcast")}},
        {"brands/degen", {}, {QStringLiteral("degen")}},
        {"languages/cplusplus", {QStringLiteral("c++"), QStringLiteral("cplusplus")}, {QStringLiteral("cpp"), QStringLiteral("cxx")}},
        {"languages/qml", {QStringLiteral("qt quick")}, {QStringLiteral("qml")}},
        {"languages/typescript", {}, {QStringLiteral("typescript")}},
        {"languages/javascript", {}, {QStringLiteral("javascript")}},
        {"languages/php", {}, {QStringLiteral("php")}},
        {"platforms/linux", {QStringLiteral("gnu/linux")}, {QStringLiteral("linux")}},
        {"platforms/windows", {}, {QStringLiteral("windows"), QStringLiteral("win32"), QStringLiteral("win64")}},
        {"platforms/macos", {QStringLiteral("os x"), QStringLiteral("mac os")}, {QStringLiteral("macos")}},
        {"platforms/ios", {}, {QStringLiteral("ios"), QStringLiteral("iphone"), QStringLiteral("ipados")}},
        {"platforms/android", {}, {QStringLiteral("android")}},
        {"brands/github", {}, {QStringLiteral("github")}},
        {"brands/youtube", {}, {QStringLiteral("youtube")}},
        {"brands/telegram", {}, {QStringLiteral("telegram")}},
        {"crypto/base", {QStringLiteral("eth base"), QStringLiteral("base chain"), QStringLiteral("base network")}, {QStringLiteral("base")}},
        {"crypto/bitcoin", {}, {QStringLiteral("bitcoin"), QStringLiteral("btc")}},
        {"crypto/ethereum", {}, {QStringLiteral("ethereum"), QStringLiteral("ether"), QStringLiteral("eth")}},
        {"crypto/solana", {}, {QStringLiteral("solana"), QStringLiteral("sol")}},
        {"reactions/gem", {QStringLiteral("super rare")}, {QStringLiteral("superrare"), QStringLiteral("gem")}},
        {"crypto/nft", {}, {QStringLiteral("nft"), QStringLiteral("nfts")}},
        {"reactions/wow", {QStringLiteral("mind blown")}, {QStringLiteral("wow")}},
        {"reactions/art", {}, {QStringLiteral("art"), QStringLiteral("artist"), QStringLiteral("artwork")}},
        {"reactions/ai", {QStringLiteral("artificial intelligence")}, {QStringLiteral("ai"), QStringLiteral("llm")}},
        {"reactions/security", {}, {QStringLiteral("security"), QStringLiteral("privacy"), QStringLiteral("secure")}},
        {"reactions/code", {}, {QStringLiteral("code"), QStringLiteral("coding"), QStringLiteral("programming"), QStringLiteral("developer")}},
    };

    for (const auto& rule : rules) {
        for (const auto& phrase : rule.phrases) {
            if (text.contains(phrase, Qt::CaseInsensitive)) {
                return QString::fromLatin1(rule.icon);
            }
        }
        for (const auto& token : rule.tokens) {
            if (containsToken(text, token)) {
                return QString::fromLatin1(rule.icon);
            }
        }
    }
    return QStringLiteral("actions/heart");
}

[[nodiscard]] QString canonicalCastKey(QString castId)
{
    castId = castId.trimmed().toLower();
    if (castId.startsWith(QStringLiteral("0x"))) {
        castId.remove(0, 2);
    }
    return castId;
}

// A cast's canonical 20-byte hash is the only deduplication key. Cached
// optimistic projections may use 0x-prefixed IDs while the provider returns
// plain hexadecimal, and case can differ. Prefer authoritative network data
// over a locally projected row when both are available.
void deduplicateCastRows(QVariantList& rows)
{
    QHash<QString, qsizetype> seen{};
    QVariantList unique{};
    unique.reserve(rows.size());
    for (const auto& entry : rows) {
        const auto row = entry.toMap();
        const QString key = canonicalCastKey(row.value(QStringLiteral("castId")).toString());
        if (key.size() != 40) {
            unique.push_back(entry);
            continue;
        }
        const auto previous = seen.constFind(key);
        if (previous == seen.cend()) {
            seen.insert(key, unique.size());
            unique.push_back(entry);
            continue;
        }
        const auto existing = unique[*previous].toMap();
        const bool existingLocal = existing.value(QStringLiteral("operationKind")).toString()
            == QStringLiteral("publish-cast");
        const bool incomingLocal = row.value(QStringLiteral("operationKind")).toString()
            == QStringLiteral("publish-cast");
        if (existingLocal && !incomingLocal) {
            unique[*previous] = entry;
        } else if (existingLocal == incomingLocal
                   && row.value(QStringLiteral("richHydrated")).toBool()
                   && !existing.value(QStringLiteral("richHydrated")).toBool()) {
            unique[*previous] = entry;
        }
    }
    rows = std::move(unique);
}

// Public Farcaster v2-compatible read APIs may return 40 hex characters without
// a prefix. Protocol writes accept either form; normalize the reply target once
// at this presentation boundary rather than rejecting a valid fetched cast.
// Viewer-specific evidence cannot be reused by a different account. Traverse
// only the already-retained presentation values (no network or SQL), including
// nested quoted casts and replies. Keep public engagement totals untouched:
// their provenance is not account-scoped and unknown is not synthetic zero.
bool clearViewerFields(QVariantMap& row, const unsigned depth = 0U)
{
    bool changed = false;
    for (const QString& key : {
             QStringLiteral("likedByMe"), QStringLiteral("recastedByMe"),
             QStringLiteral("followingByMe"), QStringLiteral("followingKnown"),
             QStringLiteral("followsMe"), QStringLiteral("followsMeKnown"),
         }) {
        changed = row.remove(key) > 0 || changed;
    }
    // Providers and cached embed trees are bounded, but do not permit
    // arbitrarily deep variant nesting to exhaust the GUI stack on sign-out.
    if (depth >= 16U) return changed;
    for (auto it = row.begin(); it != row.end(); ++it) {
        const QVariant value = it.value();
        if (value.metaType().id() == QMetaType::QVariantMap) {
            QVariantMap nested = value.toMap();
            if (clearViewerFields(nested, depth + 1U)) {
                it.value() = std::move(nested);
                changed = true;
            }
        } else if (value.metaType().id() == QMetaType::QVariantList) {
            QVariantList children = value.toList();
            bool listChanged = false;
            for (qsizetype index = 0; index < children.size(); ++index) {
                if (children.at(index).metaType().id() != QMetaType::QVariantMap)
                    continue;
                QVariantMap child = children.at(index).toMap();
                if (clearViewerFields(child, depth + 1U)) {
                    children[index] = std::move(child);
                    listChanged = true;
                }
            }
            if (listChanged) {
                it.value() = std::move(children);
                changed = true;
            }
        }
    }
    return changed;
}

bool clearViewerFields(QVariantList& rows)
{
    bool changed = false;
    for (qsizetype index = 0; index < rows.size(); ++index) {
        QVariantMap row = rows.at(index).toMap();
        if (clearViewerFields(row)) {
            rows[index] = std::move(row);
            changed = true;
        }
    }
    return changed;
}

[[nodiscard]] QString canonicalProtocolCastId(const QString& castId)
{
    const QString hash = canonicalCastKey(castId);
    if (hash.size() != 40) { return {}; }
    for (const QChar character : hash) {
        const ushort code = character.unicode();
        if (!((code >= '0' && code <= '9') || (code >= 'a' && code <= 'f'))) {
            return {};
        }
    }
    return QStringLiteral("0x") + hash;
}

// Hydrated quoted casts are keyed by canonical protocol hash, not by the
// particular feed snapshot that fetched them. Never overwrite a fully
// resolved quote when a later cache-first detail response contains only an ID.
bool applyReferencePreviewCache(
    QVariantMap& row, const QHash<QString, QVariantMap>& cache,
    const QString& liveRevision = {})
{
    if (cache.isEmpty())
        return false;
    QVariantList embeds = row.value(QStringLiteral("embeds")).toList();
    bool changed = false;
    bool embedsChanged = false;
    for (qsizetype i = 0; i < embeds.size(); ++i) {
        const QVariantMap original = embeds.at(i).toMap();
        if (original.value(QStringLiteral("kind")).toString() != QStringLiteral("cast-reference"))
            continue;
        const auto it = cache.constFind(canonicalCastKey(
            original.value(QStringLiteral("castId")).toString()));
        if (it == cache.cend())
            continue;
        QVariantMap embed = original;
        for (auto value = it->cbegin(); value != it->cend(); ++value) {
            if (value.key() != QStringLiteral("kind"))
                embed.insert(value.key(), value.value());
        }
        embed.insert(QStringLiteral("kind"), QStringLiteral("cast-reference"));
        if (embed != original) {
            embeds[i] = std::move(embed);
            embedsChanged = true;
        }
    }
    if (embedsChanged) {
        row.insert(QStringLiteral("embeds"), std::move(embeds));
        changed = true;
    }
    const auto parent = cache.constFind(canonicalCastKey(
        row.value(QStringLiteral("parentCastId")).toString()));
    if (parent != cache.cend()
        && row.value(QStringLiteral("parentPreview")).toMap() != *parent) {
        row.insert(QStringLiteral("parentPreview"), *parent);
        changed = true;
    }

    // Stamp only this row's changed reference fields, not an ancestor
    // whose nested replies changed. The live batch owns one compact token.
    if (changed && !liveRevision.isEmpty())
        row.insert(QStringLiteral("_referencedRevision"), liveRevision);

    QVariantList replies = row.value(QStringLiteral("threadReplies")).toList();
    bool repliesChanged = false;
    for (qsizetype i = 0; i < replies.size(); ++i) {
        QVariantMap reply = replies.at(i).toMap();
        if (applyReferencePreviewCache(reply, cache, liveRevision)) {
            replies[i] = std::move(reply);
            repliesChanged = true;
        }
    }
    if (repliesChanged) {
        row.insert(QStringLiteral("threadReplies"), std::move(replies));
        changed = true;
    }
    return changed;
}

void updateReactionPresentation(
    QVariantMap& map,
    const QString& castId,
    const QString& kind,
    const bool active)
{
    if (canonicalCastKey(map.value(QStringLiteral("castId")).toString()) == canonicalCastKey(castId)) {
        const QString stateKey = kind == QStringLiteral("like")
            ? QStringLiteral("likedByMe")
            : QStringLiteral("recastedByMe");
        const QString countKey = kind == QStringLiteral("like")
            ? QStringLiteral("likeCount")
            : QStringLiteral("recastCount");
        const bool previous = map.value(stateKey).toBool();
        if (previous != active) {
            qulonglong count = map.value(countKey).toULongLong();
            if (active) {
                ++count;
            } else if (count > 0U) {
                --count;
            }
            map.insert(stateKey, active);
            map.insert(countKey, count);
        }
    }

    QVariantList replies = map.value(QStringLiteral("threadReplies")).toList();
    for (qsizetype index = 0; index < replies.size(); ++index) {
        QVariantMap reply = replies[index].toMap();
        updateReactionPresentation(reply, castId, kind, active);
        replies[index] = std::move(reply);
    }
    if (!replies.isEmpty()) {
        map.insert(QStringLiteral("threadReplies"), std::move(replies));
    }
}

void updateReactionPresentation(
    QVariantList& rows,
    const QString& castId,
    const QString& kind,
    const bool active)
{
    for (qsizetype index = 0; index < rows.size(); ++index) {
        auto map = rows[index].toMap();
        updateReactionPresentation(map, castId, kind, active);
        rows[index] = std::move(map);
    }
}

[[nodiscard]] bool isReplyPresentationRow(const QVariantMap& row)
{
    return row.value(QStringLiteral("isReply")).toBool() ||
        !row.value(QStringLiteral("parentCastId")).toString().isEmpty();
}

[[nodiscard]] bool isQuotePresentationRow(const QVariantMap& row)
{
    const QVariantList embeds = row.value(QStringLiteral("embeds")).toList();
    for (const QVariant& value : embeds) {
        const QVariantMap embed = value.toMap();
        if (embed.value(QStringLiteral("kind")).toString().compare(
                QStringLiteral("cast-reference"), Qt::CaseInsensitive) == 0) {
            return true;
        }
    }
    return false;
}

void enforceProfileFeedSemantics(QVariantList& rows, const QString& profileFeed)
{
    if (profileFeed != QStringLiteral("user-posts") &&
        profileFeed != QStringLiteral("user-quotes") &&
        profileFeed != QStringLiteral("user-replies")) {
        return;
    }

    for (qsizetype index = rows.size(); index > 0; --index) {
        const QVariantMap row = rows[index - 1].toMap();
        const bool reply = isReplyPresentationRow(row);
        const bool quote = !reply && isQuotePresentationRow(row);
        const bool keep = profileFeed == QStringLiteral("user-replies") ? reply
            : profileFeed == QStringLiteral("user-quotes") ? quote
            : !reply && !quote;
        if (!keep) {
            rows.removeAt(index - 1);
        }
    }
}

[[nodiscard]] bool writeRowEligibleForProfileFeed(
    const QVariantMap& row, const QString& profileFeed)
{
    const bool reply = isReplyPresentationRow(row);
    const bool quote = !reply && isQuotePresentationRow(row);
    if (profileFeed == QStringLiteral("user-posts")) {
        return !reply && !quote;
    }
    if (profileFeed == QStringLiteral("user-quotes")) {
        return quote;
    }
    if (profileFeed == QStringLiteral("user-replies")) {
        return reply;
    }
    // Local optimistic Casts cannot be classified authoritatively as Likes or
    // Popular from the write projection alone. Do not leak them into those tabs.
    return false;
}

void removeCastPresentation(QVariantList& rows, const QString& castId)
{
    for (qsizetype index = rows.size(); index > 0; --index) {
        if (canonicalCastKey(rows[index - 1].toMap().value(QStringLiteral("castId")).toString())
                == canonicalCastKey(castId)) {
            rows.removeAt(index - 1);
        }
    }
}

// A deleted reply also lives inside the current cast detail projection,
// potentially nested several levels below the top-level reply list.
void removeReplyPresentation(QVariantMap& parent, const QString& castId)
{
    const QString key = canonicalCastKey(castId);
    QVariantList replies = parent.value(QStringLiteral("threadReplies")).toList();
    QVariantList remaining;
    remaining.reserve(replies.size());
    for (const auto& entry : replies) {
        QVariantMap row = entry.toMap();
        if (canonicalCastKey(row.value(QStringLiteral("castId")).toString()) == key)
            continue;
        removeReplyPresentation(row, castId);
        remaining.push_back(row);
    }
    if (replies.size() > 0)
        parent.insert(QStringLiteral("threadReplies"), remaining);
}

[[nodiscard]] QString reactionOverrideKey(const QString& castId, const QString& kind)
{
    return kind + QChar{0x1f} + canonicalCastKey(castId);
}

void rememberReactionOverride(
    QVariantMap& overrides,
    const QString& castId,
    const QString& kind,
    const bool active)
{
    if (castId.isEmpty() || (kind != QStringLiteral("like") && kind != QStringLiteral("recast"))) {
        return;
    }
    overrides.insert(reactionOverrideKey(castId, kind), active);
}

void applyReactionOverrides(QVariantMap& map, const QVariantMap& overrides)
{
    const QString castId = canonicalCastKey(map.value(QStringLiteral("castId")).toString());
    if (!castId.isEmpty()) {
        const QString likeKey = reactionOverrideKey(castId, QStringLiteral("like"));
        if (overrides.contains(likeKey)) {
            const bool likedByMe = overrides.value(likeKey).toBool();
            map.insert(QStringLiteral("likedByMe"), likedByMe);
            if (likedByMe && map.value(QStringLiteral("likeCount")).toULongLong() == 0U) {
                map.insert(QStringLiteral("likeCount"), qulonglong{1});
            }
        }
        const QString recastKey = reactionOverrideKey(castId, QStringLiteral("recast"));
        if (overrides.contains(recastKey)) {
            const bool recastedByMe = overrides.value(recastKey).toBool();
            map.insert(QStringLiteral("recastedByMe"), recastedByMe);
            if (recastedByMe && map.value(QStringLiteral("recastCount")).toULongLong() == 0U) {
                map.insert(QStringLiteral("recastCount"), qulonglong{1});
            }
        }
    }

    QVariantList replies = map.value(QStringLiteral("threadReplies")).toList();
    for (qsizetype index = 0; index < replies.size(); ++index) {
        QVariantMap reply = replies[index].toMap();
        applyReactionOverrides(reply, overrides);
        replies[index] = std::move(reply);
    }
    if (!replies.isEmpty()) {
        map.insert(QStringLiteral("threadReplies"), std::move(replies));
    }
}

void applyReactionOverrides(QVariantList& rows, const QVariantMap& overrides)
{
    for (qsizetype index = 0; index < rows.size(); ++index) {
        auto map = rows[index].toMap();
        applyReactionOverrides(map, overrides);
        rows[index] = std::move(map);
    }
}

void applyViewerReactionSnapshotTo(QVariantMap& map, const QVariantMap& snapshot)
{
    const QString castId = canonicalCastKey(map.value(QStringLiteral("castId")).toString());
    if (!castId.isEmpty()) {
        if (snapshot.value(reactionOverrideKey(castId, QStringLiteral("like"))).toBool()) {
            map.insert(QStringLiteral("likedByMe"), true);
            if (map.value(QStringLiteral("likeCount")).toULongLong() == 0U) {
                map.insert(QStringLiteral("likeCount"), qulonglong{1});
            }
        }
        if (snapshot.value(reactionOverrideKey(castId, QStringLiteral("recast"))).toBool()) {
            map.insert(QStringLiteral("recastedByMe"), true);
            if (map.value(QStringLiteral("recastCount")).toULongLong() == 0U) {
                map.insert(QStringLiteral("recastCount"), qulonglong{1});
            }
        }
    }

    QVariantList replies = map.value(QStringLiteral("threadReplies")).toList();
    for (qsizetype index = 0; index < replies.size(); ++index) {
        QVariantMap reply = replies[index].toMap();
        applyViewerReactionSnapshotTo(reply, snapshot);
        replies[index] = std::move(reply);
    }
    if (!replies.isEmpty()) {
        map.insert(QStringLiteral("threadReplies"), std::move(replies));
    }
}

void applyViewerReactionSnapshotTo(QVariantList& rows, const QVariantMap& snapshot)
{
    for (qsizetype index = 0; index < rows.size(); ++index) {
        auto map = rows[index].toMap();
        applyViewerReactionSnapshotTo(map, snapshot);
        rows[index] = std::move(map);
    }
}

// Apply one batch by indexed cast ID in a single walk. Do not rebuild every
// feed row once per target, and do not touch embeds/text/media of unaffected
// rows. Complete network evidence is overlaid by newer optimistic writes.
[[nodiscard]] bool applyViewerReactionDeltasTo(
    QVariantMap& map,
    const QHash<QString, quint8>& deltas,
    const QVariantMap& overrides)
{
    bool changed = false;
    const QString castId = canonicalCastKey(map.value(QStringLiteral("castId")).toString());
    const auto found = deltas.constFind(castId);
    if (found != deltas.cend()) {
        const quint8 state = found.value();
        const bool liked = (state & 1U) != 0U;
        const bool recasted = (state & 2U) != 0U;
        const bool knowsLike = (state & 4U) != 0U;
        const bool knowsRecast = (state & 8U) != 0U;
        if (knowsLike) {
            map.insert(QStringLiteral("likedByMe"), liked);
        }
        if (knowsRecast) {
            map.insert(QStringLiteral("recastedByMe"), recasted);
        }
        if (liked && map.value(QStringLiteral("likeCount")).toULongLong() == 0U) {
            map.insert(QStringLiteral("likeCount"), qulonglong{1});
        }
        if (recasted && map.value(QStringLiteral("recastCount")).toULongLong() == 0U) {
            map.insert(QStringLiteral("recastCount"), qulonglong{1});
        }
        const QString likeKey = reactionOverrideKey(castId, QStringLiteral("like"));
        if (overrides.contains(likeKey)) {
            const bool value = overrides.value(likeKey).toBool();
            map.insert(QStringLiteral("likedByMe"), value);
            if (value && map.value(QStringLiteral("likeCount")).toULongLong() == 0U) {
                map.insert(QStringLiteral("likeCount"), qulonglong{1});
            }
        }
        const QString recastKey = reactionOverrideKey(castId, QStringLiteral("recast"));
        if (overrides.contains(recastKey)) {
            const bool value = overrides.value(recastKey).toBool();
            map.insert(QStringLiteral("recastedByMe"), value);
            if (value && map.value(QStringLiteral("recastCount")).toULongLong() == 0U) {
                map.insert(QStringLiteral("recastCount"), qulonglong{1});
            }
        }
        changed = true;
    }

    QVariantList replies = map.value(QStringLiteral("threadReplies")).toList();
    bool hasChangedReplies = false;
    for (qsizetype index = 0; index < replies.size(); ++index) {
        QVariantMap reply = replies.at(index).toMap();
        if (applyViewerReactionDeltasTo(reply, deltas, overrides)) {
            replies[index] = std::move(reply);
            hasChangedReplies = true;
        }
    }
    if (hasChangedReplies) {
        map.insert(QStringLiteral("threadReplies"), std::move(replies));
    }
    return changed || hasChangedReplies;
}

[[nodiscard]] bool applyViewerReactionDeltasTo(
    QVariantList& rows,
    const QHash<QString, quint8>& deltas,
    const QVariantMap& overrides)
{
    bool changed = false;
    for (qsizetype index = 0; index < rows.size(); ++index) {
        QVariantMap row = rows.at(index).toMap();
        if (applyViewerReactionDeltasTo(row, deltas, overrides)) {
            rows[index] = std::move(row);
            changed = true;
        }
    }
    return changed;
}

[[nodiscard]] QString profileCacheKey(const qulonglong fid, const QString& feed)
{
    return QString::number(fid) + QChar{0x1f} + feed;
}

[[nodiscard]] QString followingOverrideKey(const qulonglong targetFid)
{
    return QString::number(targetFid);
}

void rememberFollowingOverride(
    QVariantMap& overrides,
    const qulonglong targetFid,
    const bool isFollowing)
{
    if (targetFid == 0U) {
        return;
    }
    overrides.insert(followingOverrideKey(targetFid), isFollowing);
}

void applyFollowingOverride(QVariantMap& map, const QVariantMap& overrides)
{
    const qulonglong targetFid = map.value(QStringLiteral("fid")).toULongLong();
    if (targetFid == 0U) {
        return;
    }
    const QString key = followingOverrideKey(targetFid);
    if (overrides.contains(key)) {
        map.insert(QStringLiteral("followingByMe"), overrides.value(key).toBool());
        map.insert(QStringLiteral("followingKnown"), true);
    }
}

void applyFollowingOverrides(QVariantList& rows, const QVariantMap& overrides)
{
    for (qsizetype index = 0; index < rows.size(); ++index) {
        auto map = rows[index].toMap();
        applyFollowingOverride(map, overrides);
        rows[index] = std::move(map);
    }
}

void applyFollowsMeSnapshot(QVariantMap& map, const QVariantMap& snapshot)
{
    const qulonglong fid = map.value(QStringLiteral("fid")).toULongLong();
    if (fid == 0U) {
        return;
    }
    const QString key = QString::number(fid);
    if (!snapshot.contains(key)) {
        return;
    }
    map.insert(QStringLiteral("followsMe"), snapshot.value(key).toBool());
    map.insert(QStringLiteral("followsMeKnown"), true);
}

[[nodiscard]] bool hasHydratedCastPreview(const QVariantMap& preview)
{
    return !preview.value(QStringLiteral("castId")).toString().isEmpty() &&
        (preview.value(QStringLiteral("resolved")).toBool() ||
         !preview.value(QStringLiteral("text")).toString().isEmpty() ||
         !preview.value(QStringLiteral("displayName")).toString().isEmpty() ||
         !preview.value(QStringLiteral("avatarUrl")).toString().isEmpty() ||
         !preview.value(QStringLiteral("embeds")).toList().isEmpty());
}

void preserveReferencedPresentation(QVariantMap& incoming, const QVariantMap& previous)
{
    bool preserved = false;

    QVariantMap incomingParent = incoming.value(QStringLiteral("parentPreview")).toMap();
    const QVariantMap previousParent = previous.value(QStringLiteral("parentPreview")).toMap();
    if (!hasHydratedCastPreview(incomingParent) && hasHydratedCastPreview(previousParent)) {
        incoming.insert(QStringLiteral("parentPreview"), previousParent);
        preserved = true;
    }

    QVariantList incomingEmbeds = incoming.value(QStringLiteral("embeds")).toList();
    const QVariantList previousEmbeds = previous.value(QStringLiteral("embeds")).toList();
    for (qsizetype index = 0; index < incomingEmbeds.size(); ++index) {
        QVariantMap embed = incomingEmbeds[index].toMap();
        if (embed.value(QStringLiteral("kind")).toString() != QStringLiteral("cast-reference") ||
            hasHydratedCastPreview(embed)) {
            continue;
        }
        const QString target = canonicalCastKey(embed.value(QStringLiteral("castId")).toString());
        if (target.isEmpty()) {
            continue;
        }
        for (const QVariant& previousValue : previousEmbeds) {
            const QVariantMap previousEmbed = previousValue.toMap();
            if (previousEmbed.value(QStringLiteral("kind")).toString() != QStringLiteral("cast-reference") ||
                canonicalCastKey(previousEmbed.value(QStringLiteral("castId")).toString()) != target ||
                !hasHydratedCastPreview(previousEmbed)) {
                continue;
            }
            incomingEmbeds[index] = previousEmbed;
            preserved = true;
            break;
        }
    }
    if (preserved) {
        incoming.insert(QStringLiteral("embeds"), std::move(incomingEmbeds));
        const QString referencedRevision = previous.value(QStringLiteral("_referencedRevision")).toString();
        if (!referencedRevision.isEmpty()) {
            incoming.insert(QStringLiteral("_referencedRevision"), referencedRevision);
        }
    }
}

[[nodiscard]] QString paginationRowKey(const QVariantMap& row)
{
    const QString castKey = canonicalCastKey(row.value(QStringLiteral("castId")).toString());
    if (!castKey.isEmpty()) {
        return QStringLiteral("cast:") + castKey;
    }
    const qulonglong fid = row.value(QStringLiteral("fid")).toULongLong();
    if (fid != 0) {
        return QStringLiteral("fid:") + QString::number(fid);
    }
    return {};
}

[[nodiscard]] QList<qsizetype> reconcilePaginationPresentation(
    const QVariantList& previousRows, QVariantList& incomingRows)
{
    // Continuation is an append/reconcile contract, never a replacement contract.
    // Record precisely which existing/new rows are touched so the GUI does
    // not reprocess media, threads and reaction overlays for the entire feed.
    QVariantList reconciled = previousRows;
    QHash<QString, qsizetype> indexByKey{};
    indexByKey.reserve(reconciled.size() + incomingRows.size());
    for (qsizetype index = 0; index < reconciled.size(); ++index) {
        const QString key = paginationRowKey(reconciled[index].toMap());
        if (!key.isEmpty()) {
            indexByKey.insert(key, index);
        }
    }

    QList<qsizetype> changedIndexes{};
    changedIndexes.reserve(incomingRows.size());
    QSet<qsizetype> changedExisting{};
    for (const QVariant& value : incomingRows) {
        QVariantMap row = value.toMap();
        const QString key = paginationRowKey(row);
        if (key.isEmpty()) {
            changedIndexes.push_back(reconciled.size());
            reconciled.push_back(value);
            continue;
        }
        const auto found = indexByKey.constFind(key);
        if (found == indexByKey.cend()) {
            const qsizetype index = reconciled.size();
            indexByKey.insert(key, index);
            changedIndexes.push_back(index);
            reconciled.push_back(std::move(row));
            continue;
        }
        const qsizetype index = found.value();
        preserveReferencedPresentation(row, reconciled[index].toMap());
        reconciled[index] = std::move(row);
        if (!changedExisting.contains(index)) {
            changedExisting.insert(index);
            changedIndexes.push_back(index);
        }
    }
    incomingRows = std::move(reconciled);
    return changedIndexes;
}

[[nodiscard]] QVariantList reconcileRefreshPresentation(
    QVariantList& visibleRows, const QVariantList& refreshedRows, const QVariantList& alreadyPending)
{
    QHash<QString, qsizetype> visibleIndex{};
    visibleIndex.reserve(visibleRows.size());
    for (qsizetype index = 0; index < visibleRows.size(); ++index) {
        const QString key = paginationRowKey(visibleRows[index].toMap());
        if (!key.isEmpty()) {
            visibleIndex.insert(key, index);
        }
    }

    QHash<QString, QVariantMap> pendingByKey{};
    pendingByKey.reserve(alreadyPending.size() + refreshedRows.size());
    for (const QVariant& value : alreadyPending) {
        const QVariantMap row = value.toMap();
        const QString key = paginationRowKey(row);
        if (!key.isEmpty()) {
            pendingByKey.insert(key, row);
        }
    }

    QVariantList pending{};
    pending.reserve(alreadyPending.size() + refreshedRows.size());
    QHash<QString, bool> emitted{};
    for (const QVariant& value : refreshedRows) {
        QVariantMap row = value.toMap();
        const QString key = paginationRowKey(row);
        if (key.isEmpty()) {
            continue;
        }
        const auto visible = visibleIndex.constFind(key);
        if (visible != visibleIndex.cend()) {
            const qsizetype index = visible.value();
            preserveReferencedPresentation(row, visibleRows[index].toMap());
            visibleRows[index] = std::move(row);
            continue;
        }
        const auto priorPending = pendingByKey.constFind(key);
        if (priorPending != pendingByKey.cend()) {
            preserveReferencedPresentation(row, priorPending.value());
        }
        pending.push_back(row);
        emitted.insert(key, true);
    }

    for (const QVariant& value : alreadyPending) {
        const QVariantMap row = value.toMap();
        const QString key = paginationRowKey(row);
        if (!key.isEmpty() && !emitted.contains(key) && !visibleIndex.contains(key)) {
            pending.push_back(row);
        }
    }
    return pending;
}

}

PresentationBridge::PresentationBridge(QObject* const parent, QSettings* const settings,
    QString independentNetworkKey, QString hostedNetworkKey)
    : QObject(parent),
      m_signerStatusText{qtTrId("genycaster.bridge.sign_in_before_enabling_interactions")},
      m_statusText{qtTrId("genycaster.bridge.starting_local_read_runtime")},
      m_settings{settings}
{
    // The composition root supplies provider-specific persisted keys. A
    // standalone presentation test defaults to provider-neutral route keys.
    if (!independentNetworkKey.trimmed().isEmpty()
        && !hostedNetworkKey.trimmed().isEmpty()
        && independentNetworkKey != hostedNetworkKey) {
        m_independentNetworkKey = std::move(independentNetworkKey);
        m_hostedNetworkKey = std::move(hostedNetworkKey);
    }
    m_preferredNetwork = m_independentNetworkKey;
    if (m_settings != nullptr) {
        m_initialSetupCompleted = m_settings->value(
            QStringLiteral("setup/onboardingVersion"), 0).toInt() >= kInitialSetupVersion;
        m_showSetupAfterSignOut = m_settings->value(
            QStringLiteral("setup/showAfterSignOut"), false).toBool();
        m_legalConsentAccepted = m_settings->value(
            QStringLiteral("setup/legalConsentVersion"), 0).toInt() >= kLegalConsentVersion;
        m_feedPageSize = std::clamp(m_settings->value(QStringLiteral("read/feedPageSize"), 20).toInt(), 1, 100);
        m_contextHydrationLimit = std::clamp(
            m_settings->value(QStringLiteral("read/contextHydrationLimit"), 40).toInt(), 1, 100);
        m_linkPreviewPrefetchEnabled = m_settings->value(
            QStringLiteral("read/linkPreviewPrefetchEnabled"), true).toBool();
        m_inlineYouTubeEnabled = m_settings->value(
            QStringLiteral("read/inlineYouTubeEnabled"), true).toBool();
        m_bufferNewPosts = m_settings->value(QStringLiteral("read/bufferNewPosts"), true).toBool();
        const QString network = m_settings->value(
            QStringLiteral("connection/preferredNetwork"), m_independentNetworkKey).toString();
        if (network == m_independentNetworkKey || network == m_hostedNetworkKey) {
            m_preferredNetwork = network;
        }
    }
}

QString PresentationBridge::architectureState() const
{
    return QStringLiteral("Phase 5F · network-aware durable writes with restart-safe social state");
}

bool PresentationBridge::isStrictSelfHosted() const noexcept
{
    return farcaster::application::configuration::configuredDeploymentProfile()
        == farcaster::application::configuration::DeploymentProfile::StrictSelfHosted;
}

bool PresentationBridge::diagnosticsEnabled() const noexcept
{
#ifdef NDEBUG
    return false;
#else
    return true;
#endif
}

bool PresentationBridge::runtimeReady() const noexcept { return m_runtimeReady; }
bool PresentationBridge::authenticationAvailable() const noexcept { return m_authenticationAvailable; }
bool PresentationBridge::initialSetupRequired() const noexcept
{
    // The Setup surface is the only first-run/signed-out entry point.
    // Persisting consent and onboarding never grants anonymous feed access.
    // Auth session restore may complete asynchronously; keep Setup visible
    // until the verified account is actually available.
    return !m_setupBypassedForVerification
        && (!m_isAuthenticated || !m_initialSetupCompleted || m_showSetupAfterSignOut);
}
bool PresentationBridge::initialSetupCompleted() const noexcept { return m_initialSetupCompleted; }
bool PresentationBridge::legalConsentAccepted() const noexcept { return m_legalConsentAccepted; }
bool PresentationBridge::isAuthenticated() const noexcept { return m_isAuthenticated; }
bool PresentationBridge::authenticationBusy() const noexcept
{
    return m_authenticationPhase == QStringLiteral("starting") ||
        m_authenticationPhase == QStringLiteral("awaiting-approval") ||
        m_authenticationPhase == QStringLiteral("linking-farcaster");
}
QString PresentationBridge::authenticationPhase() const { return m_authenticationPhase; }
bool PresentationBridge::authenticationStateObserved() const noexcept
{
#if defined(Q_OS_WASM)
    // The first queued Guest event is provisional until the asynchronous
    // WebCrypto-backed device identity restore has actually settled.
    return m_authenticationStateObserved && !m_browserAccountRestorePending;
#else
    return m_authenticationStateObserved;
#endif
}

void PresentationBridge::finishBrowserAccountRestore() noexcept
{
#if defined(Q_OS_WASM)
    if (!m_browserAccountRestorePending) return;
    m_browserAccountRestorePending=false;
    emit authenticationStateChanged();
    // The browser splash must not disappear before this authoritative
    // result. No account, key, or credential crosses this callback.
    EM_ASM({ window.__genycasterBrowserAuthBootstrap?.(); });
#endif
}
QString PresentationBridge::authenticationRoute() const { return m_authenticationRoute; }
QString PresentationBridge::preferredNetwork() const { return m_preferredNetwork; }
QString PresentationBridge::independentNetworkKey() const { return m_independentNetworkKey; }
QString PresentationBridge::hostedNetworkKey() const { return m_hostedNetworkKey; }

bool PresentationBridge::farcasterReadConfigured() const noexcept { return m_farcasterReadConfigured; }
QString PresentationBridge::farcasterReadEndpoint() const { return m_farcasterReadEndpoint; }

void PresentationBridge::setFarcasterReadEndpoint(QString endpoint)
{
    endpoint = endpoint.trimmed();
    if (endpoint == m_farcasterReadEndpoint)
        return;
    m_farcasterReadEndpoint = std::move(endpoint);
    emit farcasterReadConfigurationChanged();
}

void PresentationBridge::setFarcasterReadConfigured(const bool configured)
{
    if (m_farcasterReadConfigured == configured)
        return;
    m_farcasterReadConfigured = configured;
    emit farcasterReadConfigurationChanged();
}

bool PresentationBridge::setPreferredNetwork(const QString& network)
{
    if (network != m_independentNetworkKey && network != m_hostedNetworkKey) {
        return false;
    }
    const bool hadExplicitProvider = m_settings != nullptr
        && m_settings->contains(QStringLiteral("network/preferredReadProviderId"));
    if (m_preferredNetwork == network && !hadExplicitProvider) return true;
    m_preferredNetwork = network;
    if (m_settings != nullptr) {
        m_settings->setValue(QStringLiteral("connection/preferredNetwork"), network);
        // An explicit provider selection must not silently return after the
        // user switches back to the legacy network preference controls.
        m_settings->remove(QStringLiteral("network/preferredReadProviderId"));
    }
    emit preferredNetworkChanged(network);
    return true;
}
bool PresentationBridge::authenticationApprovalAvailable() const noexcept
{
    return !m_authenticationApprovalUrl.isEmpty();
}
QString PresentationBridge::authenticationErrorText() const { return m_authenticationErrorText; }
QString PresentationBridge::accountIdentityIssuer() const { return m_accountIdentityIssuer; }

bool PresentationBridge::nativeCustodyAccount() const noexcept
{
    return m_isAuthenticated
        && m_accountIdentityIssuer == QStringLiteral("hypersnap:native-registry");
}

bool PresentationBridge::farcasterCustodyAccount() const noexcept
{
    return m_isAuthenticated
        && m_accountIdentityIssuer == QStringLiteral("farcaster:optimism-id-registry");
}

QString PresentationBridge::accountIdentityBadge() const
{
    if (!m_isAuthenticated || m_accountIdentityIssuer.isEmpty()) return {};
    if (m_accountIdentityIssuer == QStringLiteral("genycaster:device-local"))
        return qtTrId("genycaster.setup.remembered_device_label");
    if (nativeCustodyAccount())
        return qtTrId("genycaster.settings.hypersnap_label");
    if (m_accountIdentityIssuer == QStringLiteral("farcaster:optimism-id-registry"))
        return qtTrId("genycaster.settings.farcaster_label");
    if (m_authenticationRoute == QStringLiteral("recovery"))
        return qtTrId("genycaster.setup.recovery_verified");
    if (m_authenticationRoute == QStringLiteral("farcaster"))
        return qtTrId("genycaster.shell.farcaster_sign_in_openproof_verification");
    return qtTrId("genycaster.shell.verified_by_openproof");
}
QString PresentationBridge::accountName() const { return m_accountName; }
QString PresentationBridge::accountUsername() const
{
    // A native HyperSnap account has no registered username namespace.
    // Do not expose a provider fallback as a social handle anywhere in QML.
    return nativeCustodyAccount() ? QString{} : m_accountUsername;
}
QString PresentationBridge::accountAvatarUrl() const { return m_accountAvatarUrl; }
qulonglong PresentationBridge::accountFid() const noexcept { return m_accountFid; }
QVariantMap PresentationBridge::accountProfile() const { return m_accountProfile; }
bool PresentationBridge::writeReady() const noexcept { return m_writeReady; }
QString PresentationBridge::signerPhase() const { return m_signerPhase; }
bool PresentationBridge::signerBusy() const noexcept { return m_signerBusy; }
QString PresentationBridge::signerStatusText() const { return m_signerStatusText; }
QString PresentationBridge::signerErrorText() const { return m_signerErrorText; }
bool PresentationBridge::writeBusy() const noexcept { return m_writeBusy; }
QString PresentationBridge::writePhase() const { return m_writePhase; }
QString PresentationBridge::writeStatusText() const { return m_writeStatusText; }
QString PresentationBridge::writeErrorText() const { return m_writeErrorText; }
QString PresentationBridge::lastPublishedCastId() const { return m_lastPublishedCastId; }
QString PresentationBridge::lastRemovedCastId() const { return m_lastRemovedCastId; }
QString PresentationBridge::activeView() const { return m_activeView; }
QString PresentationBridge::activeFeed() const { return m_activeFeed; }
QString PresentationBridge::profileFeed() const { return m_profileFeed; }
QString PresentationBridge::identityName() const { return m_identityName; }
qulonglong PresentationBridge::identityFid() const noexcept { return m_identityFid; }
QString PresentationBridge::statusText() const { return m_statusText; }
QString PresentationBridge::errorText() const { return m_errorText; }
QString PresentationBridge::diagnosticText() const { return m_diagnosticText; }
bool PresentationBridge::isBusy() const noexcept { return m_isBusy; }
bool PresentationBridge::isStale() const noexcept { return m_isStale; }
bool PresentationBridge::isOffline() const noexcept { return m_isOffline; }
bool PresentationBridge::sourceUnavailable() const noexcept { return m_sourceUnavailable; }
bool PresentationBridge::networkReachabilityKnown() const noexcept { return m_networkReachabilityKnown; }
bool PresentationBridge::hasMore() const noexcept { return m_cachedFeedHasMore || !m_next.isEmpty(); }
bool PresentationBridge::cachedFeedHasMore() const noexcept { return m_cachedFeedHasMore; }
bool PresentationBridge::hasReadActivity() const noexcept { return m_hasReadActivity; }
bool PresentationBridge::feedStarted() const noexcept { return m_feedStarted; }
QVariantList PresentationBridge::rows() const { return m_rows; }
QVariantMap PresentationBridge::profileRowSnapshot() const
{
    if (m_activeView != QStringLiteral("profile")) return {};
    return m_profileRankSnapshot.capture(m_rows);
}
QVariantList PresentationBridge::profileRowOrder(
    const QString& token, const QString& feed, const QString& mode, const QString& metric) const
{
    if (m_activeView != QStringLiteral("profile") || feed != m_profileFeed) return {};
    return m_profileRankSnapshot.order(token, feed == QStringLiteral("user-popular"), mode, metric);
}
void PresentationBridge::publishRowsChanged()
{
    m_profileRankSnapshot.invalidate();
    emit rowsChanged();
}
QVariantList PresentationBridge::explorerArtRows() const { return m_explorerArtRows; }
QVariantList PresentationBridge::followingStoryProfiles() const
{
    // Only a verified signed-in identity and its Following graph may enter
    // this strip. Followees without a cast in the bounded Following window
    // remain visible with a subdued ring; unknown activity is never "fresh".
    if (!m_isAuthenticated || m_accountFid == 0U
        || m_accountFid != m_followingStoriesViewerFid) {
        return {};
    }
    QVariantList following{};
    following.reserve(m_followingStoryProfiles.size());
    QSet<qulonglong> seen{};
    seen.insert(m_accountFid);
    for (const auto& candidate : m_followingStoryProfiles) {
        auto profile = candidate.toMap();
        const qulonglong fid = profile.value(QStringLiteral("fid")).toULongLong();
        if (fid == 0U || seen.contains(fid)) { continue; }
        seen.insert(fid);
        const auto activity = m_followingStoryActivity.constFind(fid);
        if (activity != m_followingStoryActivity.cend()) {
            for (auto it = activity->cbegin(); it != activity->cend(); ++it) {
                profile.insert(it.key(), it.value());
            }
        }
        following.push_back(profile);
    }
    std::ranges::sort(following, [](const QVariant& a, const QVariant& b) {
        const auto lhs = a.toMap();
        const auto rhs = b.toMap();
        const qint64 left = lhs.value(QStringLiteral("createdAtMs")).toLongLong();
        const qint64 right = rhs.value(QStringLiteral("createdAtMs")).toLongLong();
        return left == right
            ? lhs.value(QStringLiteral("fid")).toULongLong()
                < rhs.value(QStringLiteral("fid")).toULongLong()
            : left > right;
    });
    QVariantMap own{
        {QStringLiteral("fid"), m_accountFid},
        {QStringLiteral("username"), m_accountUsername},
        {QStringLiteral("displayName"), m_accountName},
        {QStringLiteral("avatarUrl"), m_accountAvatarUrl},
        {QStringLiteral("isSelf"), true},
    };
    following.prepend(std::move(own));
    return following;
}
bool PresentationBridge::explorerArtBusy() const noexcept { return m_explorerArtBusy; }
QVariantMap PresentationBridge::detail() const { return m_detail; }

namespace {
[[nodiscard]] QVariantList normalizedAccountBookmarks(const QVariantList& source)
{
    QVariantList items;
    QHash<QString,qsizetype> positions;
    for(const auto& entry : source) {
        auto cast=entry.toMap();
        const auto id=canonicalProtocolCastId(cast.value(QStringLiteral("castId")).toString());
        if(id.isEmpty())continue;
        cast.insert(QStringLiteral("castId"),id);
        const auto previous=positions.constFind(id);
        if(previous!=positions.cend()) {
            auto earlier=items.at(*previous).toMap();
            // Keep the richest available preview, never duplicate one hash.
            if(cast.value(QStringLiteral("text")).toString().size() >
               earlier.value(QStringLiteral("text")).toString().size())
                earlier.insert(QStringLiteral("text"),cast.value(QStringLiteral("text")));
            for(const auto& key : {QStringLiteral("authorFid"),QStringLiteral("author"),
                QStringLiteral("username"),QStringLiteral("displayName"),
                QStringLiteral("avatarUrl"),QStringLiteral("createdAtMs")}) {
                if((earlier.value(key).toString().isEmpty()
                    || (key==QStringLiteral("authorFid")
                        && earlier.value(key).toULongLong()==0)) &&
                   !cast.value(key).toString().isEmpty())
                    earlier.insert(key,cast.value(key));
            }
            for(const auto& key : {QStringLiteral("embeds"), QStringLiteral("parentCastId"),
                QStringLiteral("parentUrl"), QStringLiteral("channelId"),
                QStringLiteral("channelName"), QStringLiteral("channelImageUrl"),
                QStringLiteral("replyCount"), QStringLiteral("recastCount"),
                QStringLiteral("likeCount"), QStringLiteral("viewCount"),
                QStringLiteral("richHydrated")}) {
                if(!earlier.contains(key) && cast.contains(key))
                    earlier.insert(key,cast.value(key));
            }
            earlier.insert(QStringLiteral("priority"),std::max(
                earlier.value(QStringLiteral("priority")).toInt(),
                cast.value(QStringLiteral("priority")).toInt()));
            earlier.insert(QStringLiteral("savedAtMs"),std::max(
                earlier.value(QStringLiteral("savedAtMs")).toLongLong(),
                cast.value(QStringLiteral("savedAtMs")).toLongLong()));
            items[*previous]=std::move(earlier);
        }else{
            positions.insert(id,items.size());
            items.push_back(cast);
        }
    }
    std::stable_sort(items.begin(),items.end(),[](const QVariant& lhs,const QVariant& rhs) {
        const auto left=lhs.toMap(),right=rhs.toMap();
        const int a=left.value(QStringLiteral("priority")).toInt(),
                  b=right.value(QStringLiteral("priority")).toInt();
        if(a!=b)return a>b;
        return left.value(QStringLiteral("savedAtMs")).toLongLong() >
               right.value(QStringLiteral("savedAtMs")).toLongLong();
    });
    return items.mid(0,200);
}
}
QStringList PresentationBridge::bookmarkedCastIds() const
{
    QStringList ids{};
    ids.reserve(m_bookmarkedCasts.size());
    for (const auto& item : m_bookmarkedCasts) {
        const QString id = canonicalProtocolCastId(item.toMap().value(QStringLiteral("castId")).toString());
        if (!id.isEmpty())
            ids.push_back(id);
    }
    return ids;
}

QVariantList PresentationBridge::bookmarkedCasts() const { return m_bookmarkedCasts; }

void PresentationBridge::toggleBookmark(const QVariantMap& cast)
{
    // Canonical Farcaster cast hash is the unique owner-scoped bookmark key.
    // The Genycaster account API stores the cross-device mutation receipts.
    if (!m_isAuthenticated || m_accountFid == 0)
        return;
    const QString id = canonicalProtocolCastId(cast.value(QStringLiteral("castId")).toString());
    if (id.isEmpty())
        return;
    for (qsizetype index = 0; index < m_bookmarkedCasts.size(); ++index) {
        if (canonicalProtocolCastId(m_bookmarkedCasts.at(index).toMap().value(
                QStringLiteral("castId")).toString()) == id) {
            m_bookmarkedCasts.removeAt(index);
            if (m_settings) {
                m_settings->setValue(QStringLiteral("bookmarks/account_%1").arg(m_accountFid),
                    m_bookmarkedCasts);
                m_settings->sync();
            }
            emit bookmarksChanged();
            emit bookmarkMutated(id, true);
            return;
        }
    }
    QVariantMap saved{};
    saved.insert(QStringLiteral("castId"), id);
    for (const QString& key : {QStringLiteral("authorFid"), QStringLiteral("author"),
                               QStringLiteral("username"), QStringLiteral("displayName"),
                               QStringLiteral("avatarUrl"), QStringLiteral("createdAtMs")}) {
        if (cast.contains(key))
            saved.insert(key, cast.value(key));
    }
    saved.insert(QStringLiteral("text"), cast.value(QStringLiteral("text")).toString().left(1200));
    // Preserve rich payload on the saving device. The account service stores
    // a bounded portable preview; other devices hydrate by canonical cast ID.
    for (const auto& key : {QStringLiteral("embeds"), QStringLiteral("parentCastId"),
                             QStringLiteral("parentUrl"), QStringLiteral("channelId"),
                             QStringLiteral("channelName"), QStringLiteral("channelImageUrl"),
                             QStringLiteral("replyCount"), QStringLiteral("recastCount"),
                             QStringLiteral("likeCount"), QStringLiteral("viewCount")}) {
        if (cast.contains(key))
            saved.insert(key, cast.value(key));
    }
    saved.insert(QStringLiteral("richHydrated"),
        cast.contains(QStringLiteral("embeds")));
    saved.insert(QStringLiteral("priority"),0);
    saved.insert(QStringLiteral("savedAtMs"),QDateTime::currentMSecsSinceEpoch());
    m_bookmarkedCasts.prepend(std::move(saved));
    m_bookmarkedCasts=normalizedAccountBookmarks(m_bookmarkedCasts);
    if (m_bookmarkedCasts.size() > 200)
        m_bookmarkedCasts = m_bookmarkedCasts.mid(0, 200);
    if (m_settings) {
        m_settings->setValue(QStringLiteral("bookmarks/account_%1").arg(m_accountFid),
            m_bookmarkedCasts);
        m_settings->sync();
    }
    emit bookmarksChanged();
    emit bookmarkMutated(id, false);
}

QVariantList PresentationBridge::topicPreviewCasts() const
{
    return m_topicPreviewCasts;
}

void PresentationBridge::hydrateTopicCasts(const QStringList& castIds)
{
    if (!m_isAuthenticated || !m_accountFid) return;
    QStringList pending;
    for (const auto& supplied : castIds) {
        const auto hash = canonicalProtocolCastId(supplied);
        if (hash.isEmpty() || pending.contains(hash)) continue;
        bool cached = false;
        for (const auto& preview : m_topicPreviewCasts) {
            if (preview.toMap().value(QStringLiteral("castId")).toString() == hash) {
                cached = true;
                break;
            }
        }
        if (cached) continue;
        // Reference previews share the read-service request pool. A hash
        // already resolved as a quote/parent must be reused here rather
        // than requesting it again from a pool that suppresses duplicates.
        const auto referenced = m_referencedPreviewCache.constFind(hash);
        if (referenced != m_referencedPreviewCache.cend()
            && canonicalProtocolCastId(referenced.value().value(
                QStringLiteral("castId")).toString()) == hash) {
            applyHydratedTopicCast(hash, referenced.value());
            continue;
        }
        pending.push_back(hash);
        if (pending.size() >= 8) break;
    }
    if (!pending.isEmpty()) emit topicHydrationRequested(pending);
}

void PresentationBridge::applyHydratedTopicCast(QString castId, QVariantMap cast)
{
    if (!m_isAuthenticated || !m_accountFid) return;
    const auto hash = canonicalProtocolCastId(castId);
    if (hash.isEmpty() || canonicalProtocolCastId(
        cast.value(QStringLiteral("castId")).toString()) != hash) return;
    // Indexed providers may return bare 40-hex hashes while the topic index and QML
    // membership keys use 0x-prefixed hashes. Normalize at the presentation
    // boundary so hydrated previews cannot disappear from the topic filter.
    cast.insert(QStringLiteral("castId"), hash);
    for (qsizetype index = 0; index < m_topicPreviewCasts.size(); ++index) {
        const auto existing = m_topicPreviewCasts.at(index).toMap();
        if (existing.value(QStringLiteral("castId")).toString() != hash) continue;
        if (existing == cast) return;
        m_topicPreviewCasts[index] = std::move(cast);
        emit topicPreviewCastsChanged();
        return;
    }
    m_topicPreviewCasts.append(std::move(cast));
    if (m_topicPreviewCasts.size() > 90)
        m_topicPreviewCasts.remove(0, m_topicPreviewCasts.size() - 90);
    emit topicPreviewCastsChanged();
}

void PresentationBridge::hydrateBookmarkedCasts(const QStringList& castIds)
{
    if (!m_isAuthenticated || m_accountFid == 0) return;
    QStringList pending;
    for (const auto& supplied : castIds) {
        const QString hash = canonicalProtocolCastId(supplied);
        if (hash.isEmpty() || pending.contains(hash)) continue;
        const QVariantMap saved = bookmarkEntry(hash);
        if (saved.isEmpty() || saved.value(QStringLiteral("richHydrated")).toBool()) continue;
        pending.push_back(hash);
        if (pending.size() >= 12) break; // visible-only bounded read interest
    }
    if (!pending.isEmpty()) emit bookmarkHydrationRequested(pending);
}

void PresentationBridge::applyHydratedBookmark(QString castId, QVariantMap resolved)
{
    if (!m_isAuthenticated || !m_accountFid) return;
    const QString hash = canonicalProtocolCastId(castId);
    if (hash.isEmpty() || canonicalProtocolCastId(
        resolved.value(QStringLiteral("castId")).toString()) != hash) return;
    for (qsizetype index = 0; index < m_bookmarkedCasts.size(); ++index) {
        auto saved = m_bookmarkedCasts.at(index).toMap();
        if (saved.value(QStringLiteral("castId")).toString() != hash) continue;
        // Never replace bookmark priority, timestamps or local mutation state
        // with values from the read provider. The network supplies cast data.
        for (const auto& key : {QStringLiteral("authorFid"), QStringLiteral("author"),
                QStringLiteral("username"), QStringLiteral("displayName"),
                QStringLiteral("avatarUrl"), QStringLiteral("createdAtMs"),
                QStringLiteral("text"), QStringLiteral("embeds"),
                QStringLiteral("parentCastId"), QStringLiteral("parentUrl"),
                QStringLiteral("channelId"), QStringLiteral("channelName"),
                QStringLiteral("channelImageUrl"), QStringLiteral("replyCount"),
                QStringLiteral("recastCount"), QStringLiteral("likeCount")}) {
            if (resolved.contains(key)) saved.insert(key, resolved.value(key));
        }
        saved.insert(QStringLiteral("richHydrated"), true);
        if (saved == m_bookmarkedCasts.at(index).toMap()) return;
        m_bookmarkedCasts[index] = saved;
        if (m_settings) {
            m_settings->setValue(QStringLiteral("bookmarks/account_%1").arg(m_accountFid),
                m_bookmarkedCasts);
            m_settings->sync();
        }
        emit bookmarksChanged(); // never emit bookmarkMutated for read hydration
        return;
    }
}

QVariantMap PresentationBridge::bookmarkEntry(const QString& castId) const
{
    const auto id=canonicalProtocolCastId(castId);
    for(const auto& item:m_bookmarkedCasts) {
        const auto cast=item.toMap();
        if(canonicalProtocolCastId(cast.value(QStringLiteral("castId")).toString())==id)
            return cast;
    }
    return {};
}

void PresentationBridge::removeBookmark(const QString& castId)
{
    const auto saved=bookmarkEntry(castId);
    if(!saved.isEmpty())toggleBookmark(saved);
}

void PresentationBridge::setBookmarkPriority(const QString& castId,int priority)
{
    if(!m_isAuthenticated||!m_accountFid||priority<0||priority>2)return;
    const auto id=canonicalProtocolCastId(castId);
    for(qsizetype i=0;i<m_bookmarkedCasts.size();++i) {
        auto row=m_bookmarkedCasts.at(i).toMap();
        if(canonicalProtocolCastId(row.value(QStringLiteral("castId")).toString())!=id)
            continue;
        if(row.value(QStringLiteral("priority")).toInt()==priority)return;
        row.insert(QStringLiteral("priority"),priority);
        row.insert(QStringLiteral("savedAtMs"),QDateTime::currentMSecsSinceEpoch());
        m_bookmarkedCasts[i]=row;
        m_bookmarkedCasts=normalizedAccountBookmarks(m_bookmarkedCasts);
        if(m_settings) {
            m_settings->setValue(QStringLiteral("bookmarks/account_%1").arg(m_accountFid),
                                 m_bookmarkedCasts);
            m_settings->sync();
        }
        emit bookmarksChanged();
        emit bookmarkMutated(id,false);
        return;
    }
}

void PresentationBridge::applyCloudBookmarkChanges(const QVariantList& changes)
{
    if (!m_isAuthenticated || m_accountFid == 0) return;
    bool modified = false;
    for (const auto& value : changes) {
        const QVariantMap change = value.toMap();
        const QString id = canonicalProtocolCastId(
            change.value(QStringLiteral("cast_hash")).toString());
        if (id.isEmpty()) continue;
        qsizetype match = -1;
        for (qsizetype i = 0; i < m_bookmarkedCasts.size(); ++i) {
            if (canonicalProtocolCastId(m_bookmarkedCasts.at(i).toMap()
                    .value(QStringLiteral("castId")).toString()) == id) {
                match = i;
                break;
            }
        }
        if (change.value(QStringLiteral("is_deleted")).toBool()) {
            if (match >= 0) {
                m_bookmarkedCasts.removeAt(match);
                modified = true;
            }
            continue;
        }
        QVariantMap row = match>=0?m_bookmarkedCasts.at(match).toMap()
            :QVariantMap{{QStringLiteral("castId"),id}};
        const QVariantMap preview=change.value(QStringLiteral("preview")).toMap();
        for (const QString& key : {QStringLiteral("authorFid"),QStringLiteral("author"),
             QStringLiteral("username"),QStringLiteral("displayName"),
             QStringLiteral("avatarUrl"),QStringLiteral("createdAtMs"),
             QStringLiteral("text")}) {
            const auto previewValue=preview.value(key);
            if(!previewValue.isNull() && !previewValue.toString().isEmpty()
               && (key!=QStringLiteral("authorFid") || previewValue.toULongLong()>0))
                row.insert(key,previewValue);
        }
        // Until server schema v5 is active, feed rows can fill known metadata.
        for(const auto& known:m_rows) {
            const auto cast=known.toMap();
            if(canonicalProtocolCastId(cast.value(QStringLiteral("castId")).toString())!=id)
                continue;
            for(const QString& key : {QStringLiteral("authorFid"),QStringLiteral("author"),
                QStringLiteral("username"),QStringLiteral("displayName"),
                QStringLiteral("avatarUrl"),QStringLiteral("createdAtMs"),
                QStringLiteral("text")}) {
                if(row.value(key).toString().isEmpty() && !cast.value(key).toString().isEmpty())
                    row.insert(key,cast.value(key));
            }
            break;
        }
        if(change.contains(QStringLiteral("priority")))
            row.insert(QStringLiteral("priority"),
                       change.value(QStringLiteral("priority")).toInt());
        if(change.contains(QStringLiteral("changed_at"))) {
            const auto date=QDateTime::fromString(
                change.value(QStringLiteral("changed_at")).toString(),Qt::ISODate);
            if(date.isValid())row.insert(QStringLiteral("savedAtMs"),date.toMSecsSinceEpoch());
        }
        if(match>=0) {
            if(row!=m_bookmarkedCasts.at(match).toMap()) {
                m_bookmarkedCasts[match]=std::move(row);
                modified=true;
            }
        }else {
            m_bookmarkedCasts.prepend(std::move(row));
            modified=true;
        }
    }
    const auto cleaned=normalizedAccountBookmarks(m_bookmarkedCasts);
    if(cleaned!=m_bookmarkedCasts) {
        m_bookmarkedCasts=cleaned;
        modified=true;
    }
    if (!modified) return;
    if (m_settings) {
        m_settings->setValue(QStringLiteral("bookmarks/account_%1").arg(m_accountFid),
                             m_bookmarkedCasts);
        m_settings->sync();
    }
    // Remote replays must never enqueue their own mutations.
    emit bookmarksChanged();
}
QVariantList PresentationBridge::searchResults() const { return m_searchResults; }
bool PresentationBridge::searchBusy() const noexcept { return m_searchBusy; }
QString PresentationBridge::searchErrorText() const { return m_searchErrorText; }
QVariantList PresentationBridge::notificationRows() const { return m_notificationRows; }
bool PresentationBridge::notificationsBusy() const noexcept { return m_notificationsBusy; }
QString PresentationBridge::notificationsErrorText() const { return m_notificationsErrorText; }
bool PresentationBridge::notificationsHasMore() const noexcept { return !m_notificationNext.isEmpty(); }
int PresentationBridge::notificationUnreadCount() const noexcept { return m_notificationUnreadCount; }
bool PresentationBridge::hasUnreadNotifications() const noexcept { return m_notificationUnreadCount > 0; }
bool PresentationBridge::desktopNotificationEnabled() const
{
    if (!m_settings || !m_isAuthenticated || !m_desktopNotificationAvailable || m_accountFid == 0 || m_accountIdentityIssuer.isEmpty()) return false;
    const auto network = nativeCustodyAccount() ? QStringLiteral("hypersnap") : QStringLiteral("farcaster");
    return m_settings->value(QStringLiteral("notifications/desktop/%1/%2").arg(network).arg(m_accountFid), false).toBool();
}

void PresentationBridge::setDesktopNotificationAvailable(bool available)
{
    if (m_desktopNotificationAvailable == available) return;
    m_desktopNotificationAvailable = available;
    emit desktopNotificationPreferenceChanged();
}

void PresentationBridge::setDesktopNotificationEnabled(bool enabled)
{
    if (!m_settings || !m_isAuthenticated || !m_desktopNotificationAvailable || m_accountFid == 0 || m_accountIdentityIssuer.isEmpty()) return;
    const auto network = nativeCustodyAccount() ? QStringLiteral("hypersnap") : QStringLiteral("farcaster");
    m_settings->setValue(QStringLiteral("notifications/desktop/%1/%2").arg(network).arg(m_accountFid), enabled);
    m_settings->sync();
    emit desktopNotificationPreferenceChanged();
}

void PresentationBridge::activateNotificationInbox()
{
    if (m_isAuthenticated && m_runtimeReady) emit notificationInboxActivationRequested();
}

int PresentationBridge::feedPageSize() const noexcept { return m_feedPageSize; }
int PresentationBridge::contextHydrationLimit() const noexcept { return m_contextHydrationLimit; }
bool PresentationBridge::linkPreviewPrefetchEnabled() const noexcept { return m_linkPreviewPrefetchEnabled; }
bool PresentationBridge::inlineYouTubeEnabled() const noexcept { return m_inlineYouTubeEnabled; }
bool PresentationBridge::bufferNewPosts() const noexcept { return m_bufferNewPosts; }
int PresentationBridge::pendingNewPostCount() const noexcept { return static_cast<int>(m_pendingFeedRows.size()); }

void PresentationBridge::beginIntent(QString status)
{
    ++m_permalinkGeneration;
    m_hasReadActivity = true;
    m_isBusy = true;
    // Starting a cache read/recovery attempt is not evidence of recovery.
    // Keep the last failure until a terminal read result replaces it.
    m_statusText = std::move(status);
    emit stateChanged();
}

bool PresentationBridge::consumeRecoveryProbe() noexcept
{
    return std::exchange(m_allowRecoveryProbeForNextIntent, false);
}

void PresentationBridge::openIdentity(const QString& username)
{
    const QString canonical = username.trimmed();
    if (canonical.isEmpty()) {
        m_errorText = qtTrId("genycaster.bridge.enter_a_farcaster_username");
        emit stateChanged();
        return;
    }
    m_shouldOpenFollowingAfterIdentity = true;
    beginIntent(qtTrId("genycaster.bridge.checking_local_identity"));
    emit identityRequested(canonical, consumeRecoveryProbe());
}

void PresentationBridge::selectFeed(const QString& feed)
{
    if (!m_runtimeReady) {
        m_errorText = qtTrId("genycaster.bridge.the_local_read_runtime_is_still_starting");
        emit stateChanged();
        return;
    }
    if (feed == QStringLiteral("following") && (!m_isAuthenticated || m_accountFid == 0)) {
        m_errorText = qtTrId("genycaster.bridge.open_an_identity_before_reading_following");
        emit stateChanged();
        return;
    }
    const QString nextFeed = feed == QStringLiteral("following")
        ? QStringLiteral("following")
        : feed == QStringLiteral("nfts") ? QStringLiteral("nfts")
        : feed == QStringLiteral("developers") ? QStringLiteral("developers")
        : feed == QStringLiteral("recent") ? QStringLiteral("recent")
        : feed == QStringLiteral("conversations") ? QStringLiteral("conversations")
        : QStringLiteral("trending");
    if (m_activeView != QStringLiteral("feed") || m_activeFeed != nextFeed) {
        m_pendingFeedRows.clear();
        m_bufferNextFeedRefresh = false;
        m_feedSourceSwitchPending = true;
    }
    clearDetailHistory();
    m_activeView = QStringLiteral("feed");
    m_feedStarted = true;
    m_activeFeed = nextFeed;
    m_channelId.clear();
    m_next.clear();
    m_cachedFeedHasMore = false;
    m_localNextOffset = 0;
    m_localWindowPending = false;
    beginIntent(qtTrId("genycaster.bridge.reading_cached_feed"));
    emit feedRequested(m_activeFeed,
        nextFeed == QStringLiteral("following") ? m_accountFid : m_identityFid,
        {}, {}, consumeRecoveryProbe());
}

void PresentationBridge::openChannel(const QString& channelId)
{
    const QString canonical = channelId.trimmed();
    if (canonical.isEmpty()) {
        m_errorText = qtTrId("genycaster.bridge.enter_a_channel_id");
        emit stateChanged();
        return;
    }
    if (m_activeView != QStringLiteral("feed") || m_activeFeed != QStringLiteral("channel")
        || m_channelId != canonical) {
        m_pendingFeedRows.clear();
        m_bufferNextFeedRefresh = false;
        m_feedSourceSwitchPending = true;
    }
    clearDetailHistory();
    m_activeView = QStringLiteral("feed");
    m_feedStarted = true;
    m_activeFeed = QStringLiteral("channel");
    m_channelId = canonical;
    m_next.clear();
    m_cachedFeedHasMore = false;
    m_localNextOffset = 0;
    m_localWindowPending = false;
    beginIntent(qtTrId("genycaster.bridge.reading_cached_channel"));
    emit feedRequested(
        m_activeFeed, m_identityFid, m_channelId, {}, consumeRecoveryProbe());
}


void PresentationBridge::openSearchQuery(const QString& query)
{
    QString canonical = query.trimmed();
    if (canonical.isEmpty()) {
        m_errorText = qtTrId("genycaster.bridge.enter_a_search_query");
        emit stateChanged();
        return;
    }

    if (openSharedLink(canonical)) return;
    if (canonical.startsWith(QStringLiteral("http://"), Qt::CaseInsensitive) ||
        canonical.startsWith(QStringLiteral("https://"), Qt::CaseInsensitive)) {
        const QUrl url{canonical};
        const QString host = url.host().toLower();
        const QStringList segments = url.path().split(QLatin1Char('/'), Qt::SkipEmptyParts);
        if ((host == QStringLiteral("farcaster.xyz") || host.endsWith(QStringLiteral(".farcaster.xyz"))) &&
            segments.size() >= 3 && segments[0] == QStringLiteral("~") &&
            segments[1] == QStringLiteral("channel")) {
            openChannel(segments[2]);
            return;
        }
        m_errorText = tr("This link is not a supported content address.");
        emit stateChanged();
        return;
    }

    if (canonical.startsWith(QLatin1Char('@'))) {
        canonical.remove(0, 1);
        openProfileUsername(canonical);
        return;
    }
    if (canonical.startsWith(QStringLiteral("channel:"), Qt::CaseInsensitive)) {
        openChannel(canonical.sliced(8).trimmed());
        return;
    }
    if (canonical.startsWith(QLatin1Char('/')) || canonical.startsWith(QLatin1Char('#'))) {
        canonical.remove(0, 1);
        openChannel(canonical);
        return;
    }
    const bool explicitCast = canonical.startsWith(QStringLiteral("cast:"), Qt::CaseInsensitive);
    if (explicitCast) canonical = canonical.sliced(5).trimmed();
    const auto hash = explicitCast && canonical.size() == 40 && !canonical.startsWith(QStringLiteral("0x"), Qt::CaseInsensitive)
        ? castHashPrefix(QStringLiteral("0x") + canonical) : castHashPrefix(canonical);
    if (!hash.isEmpty()) {
        canonical = hash;
        if (canonical.size() == 42) openCast(canonical);
        else {
            beginIntent(tr("Resolving cast link…"));
            emit castPermalinkRequested({}, canonical, m_permalinkGeneration);
        }
        return;
    }

    if (explicitCast || canonical.startsWith(QStringLiteral("0x"), Qt::CaseInsensitive)) {
        m_errorText = tr("This cast identifier is not valid.");
        emit stateChanged();
        return;
    }
    openProfileUsername(canonical);
}

void PresentationBridge::requestMentionSuggestions(const QString& query)
{
    clearMentionSuggestions();
    const auto text = query.trimmed();
    if (text.isEmpty() || text.size() > 64 || !m_isAuthenticated) return;
    m_mentionSearchBusy = true;
    emit mentionSuggestionsChanged();
    emit mentionSuggestionsRequested(text, m_mentionGeneration, nativeCustodyAccount());
}

void PresentationBridge::clearMentionSuggestions()
{
    ++m_mentionGeneration;
    m_mentionSuggestions.clear();
    m_mentionSearchBusy = false;
    m_mentionSearchFailed = false;
    emit mentionSuggestionsCancelled();
    emit mentionSuggestionsChanged();
}

void PresentationBridge::applyMentionSuggestions(qulonglong generation, QVariantList results,
                                                  bool busy, bool failed)
{
    if (!isCurrentMentionSearch(generation)) return;
    m_mentionSuggestions = std::move(results);
    m_mentionSearchBusy = busy;
    m_mentionSearchFailed = failed;
    emit mentionSuggestionsChanged();
}

void PresentationBridge::requestSearchSuggestions(const QString& query)
{
    QString canonical = query.trimmed();
    if (canonical.startsWith(QStringLiteral("cast:"), Qt::CaseInsensitive) ||
        !castHashPrefix(canonical).isEmpty()) {
        clearSearchSuggestions();
        return;
    }
    if (canonical.startsWith(QStringLiteral("channel:"), Qt::CaseInsensitive)) {
        canonical = canonical.sliced(8).trimmed();
    } else if (canonical.startsWith(QLatin1Char('@')) || canonical.startsWith(QLatin1Char('/')) ||
               canonical.startsWith(QLatin1Char('#'))) {
        canonical.remove(0, 1);
        canonical = canonical.trimmed();
    }
    if (canonical.size() < 2) {
        clearSearchSuggestions();
        return;
    }
    m_searchResults.clear();
    m_searchQuery = canonical;
    m_searchErrorText.clear();
    m_searchBusy = true;
    emit searchChanged();
    emit searchSuggestionsRequested(canonical);
}

void PresentationBridge::clearSearchSuggestions()
{
    const bool changed = !m_searchResults.isEmpty() || !m_searchErrorText.isEmpty() || m_searchBusy;
    m_searchResults.clear();
    m_searchQuery.clear();
    m_searchErrorText.clear();
    m_searchBusy = false;
    emit searchSuggestionsCancelled();
    if (changed) {
        emit searchChanged();
    }
}

void PresentationBridge::openNotifications()
{
    if (!m_isAuthenticated || m_accountFid == 0) {
        m_notificationRows.clear();
        m_notificationNext.clear();
        m_notificationsErrorText = qtTrId("genycaster.notifications.sign_in_required");
        m_notificationsBusy = false;
        emit notificationsChanged();
        return;
    }
    m_notificationsErrorText.clear();
    m_notificationsBusy = true;
    emit notificationsChanged();
    emit notificationsRequested({}, consumeRecoveryProbe());
}

void PresentationBridge::loadMoreNotifications()
{
    if (m_notificationsBusy || m_notificationNext.isEmpty() || m_accountFid == 0) {
        return;
    }
    m_notificationsBusy = true;
    m_notificationsErrorText.clear();
    emit notificationsChanged();
    emit notificationsRequested(m_notificationNext, false);
}

void PresentationBridge::refreshNotificationBadge()
{
    if (!m_runtimeReady || !m_isAuthenticated || m_accountFid == 0 || m_notificationBadgeBusy) {
        return;
    }
    m_notificationBadgeBusy = true;
    emit notificationBadgeRequested(false);
}

void PresentationBridge::markNotificationsRead()
{
    if (!m_isAuthenticated || m_accountFid == 0) {
        if (m_notificationUnreadCount != 0) {
            m_notificationUnreadCount = 0;
            emit notificationsChanged();
        }
        return;
    }

    // Only mark notifications the user has actually received on the visible
    // notifications surface. Using "now" here made an in-flight first page
    // appear already read and could swallow notifications that arrived while
    // the request was running.
    qlonglong watermark = m_notificationSeenAtMs;
    for (const QVariant& value : std::as_const(m_notificationRows)) {
        watermark = std::max(
            watermark,
            value.toMap().value(QStringLiteral("observedAtMs")).toLongLong());
    }
    const bool changed = m_notificationUnreadCount != 0 || watermark != m_notificationSeenAtMs;
    m_notificationSeenAtMs = watermark;
    m_notificationUnreadCount = 0;
    emit notificationSeenAtChanged(m_accountFid, m_notificationSeenAtMs);
    if (changed) {
        emit notificationsChanged();
    }
}

void PresentationBridge::rememberDetailLocation()
{
    if (m_restoringDetailHistory) return;
    // clearDetailHistory() establishes a new navigation root. Its next
    // destination comes from a shell route or feed; the old, hidden activeView
    // must not be reinserted as a spurious breadcrumb.
    if (std::exchange(m_discardNextDetailOrigin, false)) return;

    DetailLocation location{};
    if (m_activeView == QStringLiteral("cast") && !m_currentCastId.isEmpty()) {
        location.view = QStringLiteral("cast");
        location.castId = m_currentCastId;
    } else if (m_activeView == QStringLiteral("profile")
               && (m_profileFid != 0 || !m_currentProfileUsername.isEmpty())) {
        location.view = QStringLiteral("profile");
        location.profileFid = m_profileFid;
        location.profileUsername = m_currentProfileUsername;
        location.profileFeed = m_profileFeed;
        location.ownProfile = ownProfileNavigation();
    } else {
        return;
    }
    // A browser can open many quoted casts. Keep the true navigation chain,
    // but cap memory and avoid repeated entries for the same active surface.
    constexpr std::size_t maxBreadcrumbs = 24;
    if (m_detailHistory.size() >= maxBreadcrumbs)
        m_detailHistory.erase(m_detailHistory.begin());
    m_detailHistory.push_back(std::move(location));
}

void PresentationBridge::clearDetailHistory()
{
    ++m_permalinkGeneration;
    m_detailHistory.clear();
    m_discardNextDetailOrigin = true;
}

void PresentationBridge::openCast(const QString& castId)
{
    if (castId.trimmed().isEmpty()) {
        m_errorText = qtTrId("genycaster.bridge.that_cast_identifier_is_empty");
        emit stateChanged();
        return;
    }
    const QString canonical = castId.trimmed();
    if (m_activeView == QStringLiteral("cast")
        && m_currentCastId.compare(canonical, Qt::CaseInsensitive) == 0)
        return;
    rememberDetailLocation();
    m_currentCastId = canonical;
    m_activeView = QStringLiteral("cast");
    m_detail.clear();
    beginIntent(qtTrId("genycaster.bridge.reading_cached_cast"));
    emit castRequested(canonical, consumeRecoveryProbe());
}

bool PresentationBridge::updateProtocolProfile(const QVariantMap& fields)
{
    // A concurrent write is not missing signer authorization.
    if (m_writeBusy) return false;
    if (!m_isAuthenticated || m_accountFid == 0 || !m_writeReady
        || fields.isEmpty() || fields.size() > 6) {
        applyWriteState(QStringLiteral("blocked"), false, {},
            qtTrId("genycaster.profile.protocol_signer_required"));
        return false;
    }
    QVariantMap normalized{};
    for (auto it = fields.cbegin(); it != fields.cend(); ++it) {
        const QString key = it.key();
        if (key != QStringLiteral("display") && key != QStringLiteral("bio")
            && key != QStringLiteral("url") && key != QStringLiteral("pfp")
            && key != QStringLiteral("banner") && key != QStringLiteral("username")) return false;
        const QString value = it.value().toString();
        const int maximumBytes = key == QStringLiteral("display") ? 32
            : key == QStringLiteral("username") ? 20 : 256;
        if (key == QStringLiteral("username")) {
            // Native HyperSnap does not support name registration; a
            // UserDataAdd selection cannot claim an unregistered fname.
            // Keep this supported solely for Snapchain accounts.
            if (m_accountIdentityIssuer == QStringLiteral("hypersnap:native-registry"))
                return false;
            static const QRegularExpression preferredName{
                QStringLiteral("^[a-z0-9][a-z0-9-]{0,15}(\\.eth)?$")};
            if (!preferredName.match(value).hasMatch()) return false;
        }
        if (value.toUtf8().size() > maximumBytes || value.contains(QLatin1Char('\0')))
            return false;
        if ((!value.isEmpty()) && (key == QStringLiteral("pfp")
            || key == QStringLiteral("banner") || key == QStringLiteral("url"))) {
            const QUrl url{value};
            if (!url.isValid() || url.scheme() != QStringLiteral("https")
                || url.host().isEmpty() || !url.userName().isEmpty()
                || !url.password().isEmpty() || url.port() != -1)
                return false;
        }
        normalized.insert(key, value);
    }
    emit protocolProfileUpdateRequested(normalized);
    return true;
}

void PresentationBridge::openProfile()
{
    if (m_identityFid == 0) {
        m_errorText = qtTrId("genycaster.bridge.open_an_identity_first");
        emit stateChanged();
        return;
    }
    openProfileFid(m_identityFid);
}

void PresentationBridge::openMyProfile()
{
    if (!m_isAuthenticated || m_accountFid == 0) {
        m_errorText = qtTrId("genycaster.bridge.sign_in_before_opening_your_account_profile");
        emit stateChanged();
        return;
    }
    // Make the authenticated route atomic. Calling openProfileFid() first
    // dispatches a PUBLIC read and can briefly paint "Follow" and public
    // activity for our own FID, especially across HyperSnap/Farcaster
    // selectors. Replaying that public route from Back also lost ownership.
    // Reclassifying an already-active same-FID public profile as the
    // authenticated account is not a new destination. Never leave a public
    // "Follow yourself" breadcrumb behind the owner profile.
    if (!(m_activeView == QStringLiteral("profile")
          && m_profileFid == m_accountFid))
        rememberDetailLocation();
    m_profileIsOwnAccount = true;
    m_ownProfileReadReady = false;
    m_currentProfileUsername.clear();
    m_profileFid = m_accountFid;
    m_activeView = QStringLiteral("profile");
    m_cachedFeedHasMore = false;
    m_localNextOffset = 0;
    m_localWindowPending = false;
    m_profileDetailCache.remove(m_accountFid);
    // Do not show cached rows from an unrelated provider with the same
    // numeric FID while the authenticated protocol-specific read resolves.
    m_detail.clear();
    m_rows.clear();
    m_next.clear();
    publishRowsChanged();
    // Bind the required protocol before issuing ANY profile/feed request.
    emit ownProfileReadAffinityRequested(true, nativeCustodyAccount());
    beginIntent(qtTrId("genycaster.bridge.reading_cached_profile"));
    emit profileRequested(m_accountFid, false);
    emit feedRequested(m_profileFeed, m_accountFid, {}, {}, false);
}

void PresentationBridge::openProfileUsername(const QString& username)
{
    const QString canonical = username.trimmed();
    if (canonical.isEmpty()) {
        m_errorText = qtTrId("genycaster.bridge.enter_a_farcaster_username");
        emit stateChanged();
        return;
    }
    // Route immediately to a clean profile loading state. Keeping the previous
    // detail/list visible while username resolution runs leaks stale identity
    // media into the new navigation target for one or more frames.
    if (m_activeView == QStringLiteral("profile")
        && m_currentProfileUsername.compare(canonical, Qt::CaseInsensitive) == 0)
        return;
    rememberDetailLocation();
    if (m_profileIsOwnAccount)
        emit ownProfileReadAffinityRequested(false, nativeCustodyAccount());
    m_profileIsOwnAccount = false;
    m_ownProfileReadReady = false;
    m_currentProfileUsername = canonical;
    m_activeView = QStringLiteral("profile");
    m_profileFid = 0;
    m_detail.clear();
    m_rows.clear();
    m_next.clear();
    m_cachedFeedHasMore = false;
    m_localNextOffset = 0;
    m_localWindowPending = false;
    publishRowsChanged();
    beginIntent(qtTrId("genycaster.bridge.checking_local_identity"));
    emit profileUsernameRequested(canonical, consumeRecoveryProbe());
}

void PresentationBridge::resolveProfileUsername(const QString& username, const qulonglong fid)
{
    if (fid == 0 || m_activeView != QStringLiteral("profile") || m_profileFid != 0
        || m_currentProfileUsername.compare(username.trimmed(), Qt::CaseInsensitive) != 0) {
        return;
    }
    // Username -> FID is the completion of one navigation intent, not a
    // second navigation. Recording the unresolved username here creates a
    // self breadcrumb that resolves to the same profile every time Back runs.
    const QScopedValueRollback<bool> suppressHistory{m_restoringDetailHistory, true};
    openProfileFid(fid);
}

void PresentationBridge::openProfileFidText(const QString& value)
{
    // A protocol FID may exceed the exact JavaScript integer range.
    bool ok=false;
    const auto fid=value.toULongLong(&ok,10);
    if(ok && fid>0 && QString::number(fid)==value)openProfileFid(fid);
}

void PresentationBridge::openProfileFid(const qulonglong fid)
{
    if (fid == 0) {
        m_errorText = qtTrId("genycaster.bridge.that_farcaster_profile_identifier_is_invalid");
        emit stateChanged();
        return;
    }
    if (m_activeView == QStringLiteral("profile") && m_profileFid == fid) {
        // A same-FID navigation is idempotent. Do not demote an explicitly
        // authenticated own-profile read into a public profile (which would
        // briefly expose Follow and hide account-only actions).
        return;
    }
    rememberDetailLocation();
    if (m_profileIsOwnAccount)
        emit ownProfileReadAffinityRequested(false, nativeCustodyAccount());
    m_profileIsOwnAccount = false;
    m_ownProfileReadReady = false;
    m_currentProfileUsername.clear();
    m_profileFid = fid;
    m_activeView = QStringLiteral("profile");
    m_cachedFeedHasMore = false;
    m_localNextOffset = 0;
    m_localWindowPending = false;
    if (const auto detail = m_profileDetailCache.constFind(fid); detail != m_profileDetailCache.cend()) {
        m_detail = *detail;
    } else {
        m_detail.clear();
    }
    const QString cachedListKey = profileCacheKey(m_profileFid, m_profileFeed);
    if (const auto rows = m_profileListCache.constFind(cachedListKey); rows != m_profileListCache.cend()) {
        m_rows = *rows;
        m_next = m_profileNextCache.value(cachedListKey);
    } else {
        m_rows.clear();
        m_next.clear();
    }
    publishRowsChanged();
    beginIntent(qtTrId("genycaster.bridge.reading_cached_profile"));
    const bool recoveryProbe = consumeRecoveryProbe();
    emit profileRequested(m_profileFid, recoveryProbe);
    // Profile metadata and its selected timeline are independent cache-first
    // surfaces. Start both immediately: SQLite/memory can paint the screen in
    // the same turn while their network refreshes reconcile in parallel.
    emit feedRequested(m_profileFeed, m_profileFid, {}, {}, recoveryProbe);
}

void PresentationBridge::openContentProfileFid(
    const qulonglong fid, const QString& readContract,
    const bool fromOwnNotifications)
{
    // Reader selection does not determine the source protocol of a mention
    // opened from authenticated notifications. A user can be signed in to
    // Farcaster while their preferred general reader is HyperSnap. The
    // notifications scope itself is bound to the authenticated account.
    // Outside that scope, never equate numeric FIDs from distinct networks.
    const bool sameProtocol = nativeCustodyAccount()
        ? readContract == QStringLiteral("hypersnap-v2")
        : (readContract == QStringLiteral("snapchain-v1")
           || readContract == QStringLiteral("neynar-v2"));
    if (m_isAuthenticated && m_accountFid != 0 && fid == m_accountFid
        && (sameProtocol || fromOwnNotifications)) {
        // openMyProfile records the current Cast before switching to the
        // authenticated profile and restores owner-only UI atomically.
        openMyProfile();
        return;
    }
    openProfileFid(fid);
}

void PresentationBridge::openContentProfileUsername(
    const QString& username, const QString& readContract,
    const bool fromOwnNotifications)
{
    const QString target = username.trimmed();
    // HyperSnap does not have a Farcaster username namespace. Compare
    // handles only for an authenticated Farcaster session and read source.
    if (m_isAuthenticated && !nativeCustodyAccount()
        && (fromOwnNotifications || readContract == QStringLiteral("snapchain-v1")
            || readContract == QStringLiteral("neynar-v2"))
        && !m_accountUsername.isEmpty()
        && target.compare(m_accountUsername, Qt::CaseInsensitive) == 0) {
        openMyProfile();
        return;
    }
    openProfileUsername(target);
}

void PresentationBridge::selectProfileFeed(const QString& feed)
{
    if (m_profileFid == 0) {
        m_errorText = qtTrId("genycaster.bridge.open_a_profile_before_loading_profile_posts");
        emit stateChanged();
        return;
    }
    m_activeView = QStringLiteral("profile");
    m_cachedFeedHasMore = false;
    m_localNextOffset = 0;
    m_localWindowPending = false;
    const QString requestedFeed =
        feed == QStringLiteral("user-quotes") ? QStringLiteral("user-quotes") :
        feed == QStringLiteral("user-replies") ? QStringLiteral("user-replies") :
        feed == QStringLiteral("user-likes") ? QStringLiteral("user-likes") :
        feed == QStringLiteral("user-popular") ? QStringLiteral("user-popular") :
        QStringLiteral("user-posts");
    m_profileFeed = requestedFeed;
    const QString cachedListKey = profileCacheKey(m_profileFid, m_profileFeed);
    if (const auto rows = m_profileListCache.constFind(cachedListKey); rows != m_profileListCache.cend()) {
        m_rows = *rows;
        m_next = m_profileNextCache.value(cachedListKey);
    } else {
        m_rows.clear();
        m_next.clear();
    }
    QString message = qtTrId("genycaster.bridge.reading_cached_posts");
    if (m_profileFeed == QStringLiteral("user-quotes")) { message = qtTrId("genycaster.bridge.reading_cached_quotes"); }
    else if (m_profileFeed == QStringLiteral("user-replies")) { message = qtTrId("genycaster.bridge.reading_cached_replies"); }
    else if (m_profileFeed == QStringLiteral("user-likes")) { message = qtTrId("genycaster.bridge.reading_cached_likes"); }
    else if (m_profileFeed == QStringLiteral("user-popular")) { message = qtTrId("genycaster.bridge.reading_cached_popular_casts"); }
    publishRowsChanged();
    beginIntent(std::move(message));
    emit feedRequested(m_profileFeed, m_profileFid, {}, {}, consumeRecoveryProbe());
}

void PresentationBridge::openFollowers()
{
    m_socialReturnOwnProfile = ownProfileNavigation();
    m_socialReturnView = m_activeView == QStringLiteral("profile")
        ? QStringLiteral("profile")
        : QStringLiteral("feed");
    m_socialFid = m_socialReturnView == QStringLiteral("profile") && m_profileFid != 0
        ? m_profileFid
        : m_identityFid;
    if (m_socialFid == 0) {
        m_errorText = qtTrId("genycaster.bridge.open_an_identity_first");
        emit stateChanged();
        return;
    }
    m_activeView = QStringLiteral("followers");
    m_next.clear();
    m_cachedFeedHasMore = false;
    m_localNextOffset = 0;
    m_localWindowPending = false;
    beginIntent(qtTrId("genycaster.bridge.reading_cached_followers"));
    emit socialRequested(
        QStringLiteral("followers"), m_socialFid, {}, consumeRecoveryProbe());
}

void PresentationBridge::openFollowing()
{
    m_socialReturnOwnProfile = ownProfileNavigation();
    m_socialReturnView = m_activeView == QStringLiteral("profile")
        ? QStringLiteral("profile")
        : QStringLiteral("feed");
    m_socialFid = m_socialReturnView == QStringLiteral("profile") && m_profileFid != 0
        ? m_profileFid
        : m_identityFid;
    if (m_socialFid == 0) {
        m_errorText = qtTrId("genycaster.bridge.open_an_identity_first");
        emit stateChanged();
        return;
    }
    m_activeView = QStringLiteral("following");
    m_next.clear();
    m_cachedFeedHasMore = false;
    m_localNextOffset = 0;
    m_localWindowPending = false;
    beginIntent(qtTrId("genycaster.bridge.reading_cached_following"));
    emit socialRequested(
        QStringLiteral("following"), m_socialFid, {}, consumeRecoveryProbe());
}

void PresentationBridge::returnFromSocial()
{
    if (m_socialReturnView == QStringLiteral("profile") && m_profileFid != 0) {
        if (m_socialReturnOwnProfile && m_isAuthenticated && m_accountFid == m_profileFid)
            openMyProfile();
        else
            openProfileFid(m_profileFid);
        return;
    }
    showFeed();
}

void PresentationBridge::returnFromDetail()
{
    // Restore the exact previous cast/profile, including nested quote targets
    // and intermediate profile visits. Do not add a new breadcrumb while
    // replaying an existing one.
    while (!m_detailHistory.empty()) {
        DetailLocation previous = std::move(m_detailHistory.back());
        m_detailHistory.pop_back();
        // Ignore stale or duplicate breadcrumb frames. Reopening the same
        // profile/FID or Cast is intentionally idempotent, so returning such
        // a frame would consume Back without changing the visible screen.
        const bool identicalCast = previous.view == QStringLiteral("cast")
            && m_activeView == QStringLiteral("cast")
            && !previous.castId.isEmpty()
            && previous.castId.compare(m_currentCastId, Qt::CaseInsensitive) == 0;
        const bool identicalProfileFid = previous.view == QStringLiteral("profile")
            && m_activeView == QStringLiteral("profile")
            && previous.profileFid != 0 && previous.profileFid == m_profileFid
            && previous.ownProfile == ownProfileNavigation();
        const bool identicalProfileUsername = previous.view == QStringLiteral("profile")
            && m_activeView == QStringLiteral("profile")
            && previous.profileFid == 0 && m_profileFid == 0
            && !previous.profileUsername.isEmpty()
            && previous.profileUsername.compare(m_currentProfileUsername,
                Qt::CaseInsensitive) == 0;
        if (identicalCast || identicalProfileFid || identicalProfileUsername)
            continue;
        m_restoringDetailHistory = true;
        if (previous.view == QStringLiteral("cast") && !previous.castId.isEmpty()) {
            openCast(previous.castId);
        } else if (previous.view == QStringLiteral("profile")) {
            if (!previous.profileFeed.isEmpty())
                m_profileFeed = previous.profileFeed;
            if (previous.ownProfile && m_isAuthenticated
                && previous.profileFid == m_accountFid && m_accountFid != 0)
                openMyProfile();
            else if (previous.profileFid != 0)
                openProfileFid(previous.profileFid);
            else if (!previous.profileUsername.isEmpty())
                openProfileUsername(previous.profileUsername);
            else {
                m_restoringDetailHistory = false;
                continue;
            }
        } else {
            m_restoringDetailHistory = false;
            continue;
        }
        m_restoringDetailHistory = false;
        return;
    }
    showFeed();
}

void PresentationBridge::loadMore()
{
    if (m_isBusy) return;
    // The local continuation remains useful even without network access.
    // It is never interpreted as a provider continuation and never changes
    // which backend page the next online request will obtain.
    if (m_cachedFeedHasMore &&
        (m_activeView == QStringLiteral("feed") || m_activeView == QStringLiteral("profile"))) {
        if (m_localWindowPending) return;
        m_localWindowPending = true;
        m_isBusy = true;
        m_errorText.clear();
        emit stateChanged();
        emit localFeedWindowRequested(
            m_activeView == QStringLiteral("feed") ? m_activeFeed : m_profileFeed,
            m_activeView == QStringLiteral("feed")
                ? (m_activeFeed == QStringLiteral("following") ? m_accountFid : m_identityFid)
                : m_profileFid,
            m_activeView == QStringLiteral("feed") ? m_channelId : QString{},
            m_localNextOffset, 64);
        return;
    }
    if (m_next.isEmpty() || m_sourceUnavailable || m_isOffline || !m_errorText.isEmpty())
        return;
    beginIntent(qtTrId("genycaster.bridge.loading_the_next_page"));
    if (m_activeView == QStringLiteral("feed")) {
        emit feedRequested(m_activeFeed,
            m_activeFeed == QStringLiteral("following") ? m_accountFid : m_identityFid,
            m_channelId, m_next, false);
    } else if (m_activeView == QStringLiteral("profile")) {
        emit feedRequested(m_profileFeed, m_profileFid, {}, m_next, false);
    } else {
        emit socialRequested(m_activeView, m_socialFid, m_next, false);
    }
}

void PresentationBridge::applyLocalFeedWindowProgress(
    const bool hasMore, const qulonglong nextOffset)
{
    m_cachedFeedHasMore = hasMore;
    // A failed refresh may retain more visible rows than the first local
    // window. Continue from the last *known local offset*, never infer a
    // storage offset from visible row count: optimistic rows or filtered
    // profile casts are not necessarily entries in the persisted timeline.
    // Revisited cached IDs are reconciled by stable cast identity.
    m_localNextOffset = !m_errorText.isEmpty() && !m_rows.isEmpty()
        ? std::max(m_localNextOffset, nextOffset) : nextOffset;
    m_localWindowPending = false;
    emit stateChanged();
}

void PresentationBridge::applyLocalFeedWindowFailure(QString error)
{
    m_localWindowPending = false;
    m_isBusy = false;
    m_errorText = std::move(error);
    emit stateChanged();
}

void PresentationBridge::retry()
{
    retryCurrent(true);
}

void PresentationBridge::retainViewerReactionInterest(
    QString castId, const qulonglong authorFid, const qulonglong viewerFid)
{
    emit viewerReactionInterestRetained(std::move(castId), authorFid, viewerFid);
}

void PresentationBridge::releaseViewerReactionInterest(
    QString castId, const qulonglong viewerFid)
{
    emit viewerReactionInterestReleased(std::move(castId), viewerFid);
}

void PresentationBridge::refreshLatestFeed()
{
    if (m_isBusy || m_activeView != QStringLiteral("feed")) {
        return;
    }
    // An explicit Explorer refresh is not a background new-post probe. Reveal
    // already-fetched new casts immediately instead of discarding them when a
    // subsequent network refresh is unavailable.
    m_bufferNextFeedRefresh = false;
    revealPendingPosts();
    m_allowRecoveryProbeForNextIntent = true;
    if (m_activeFeed == QStringLiteral("channel")) {
        openChannel(m_channelId);
    } else {
        selectFeed(m_activeFeed);
    }
}

void PresentationBridge::persistReadPreference(const QString& key, const QVariant& value)
{
    if (m_settings != nullptr) {
        m_settings->setValue(QStringLiteral("read/") + key, value);
    }
}

void PresentationBridge::setFeedPageSize(const int value)
{
    const int bounded = std::clamp(value, 1, 100);
    if (bounded == m_feedPageSize) {
        return;
    }
    m_feedPageSize = bounded;
    persistReadPreference(QStringLiteral("feedPageSize"), bounded);
    emit readPreferencesChanged();
}

void PresentationBridge::setContextHydrationLimit(const int value)
{
    const int bounded = std::clamp(value, 1, 100);
    if (bounded == m_contextHydrationLimit) {
        return;
    }
    m_contextHydrationLimit = bounded;
    persistReadPreference(QStringLiteral("contextHydrationLimit"), bounded);
    emit readPreferencesChanged();
}

void PresentationBridge::setLinkPreviewPrefetchEnabled(const bool enabled)
{
    if (enabled == m_linkPreviewPrefetchEnabled) {
        return;
    }
    m_linkPreviewPrefetchEnabled = enabled;
    persistReadPreference(QStringLiteral("linkPreviewPrefetchEnabled"), enabled);
    emit readPreferencesChanged();
}

void PresentationBridge::setInlineYouTubeEnabled(const bool enabled)
{
    if (enabled == m_inlineYouTubeEnabled) {
        return;
    }
    m_inlineYouTubeEnabled = enabled;
    persistReadPreference(QStringLiteral("inlineYouTubeEnabled"), enabled);
    emit readPreferencesChanged();
}

void PresentationBridge::setBufferNewPosts(const bool enabled)
{
    if (enabled == m_bufferNewPosts) {
        return;
    }
    m_bufferNewPosts = enabled;
    persistReadPreference(QStringLiteral("bufferNewPosts"), enabled);
    if (!enabled && !m_pendingFeedRows.isEmpty()) {
        revealPendingPosts();
    }
    emit readPreferencesChanged();
}

void PresentationBridge::revealPendingPosts()
{
    if (m_pendingFeedRows.isEmpty()) {
        return;
    }
    QVariantList merged{};
    merged.reserve(m_pendingFeedRows.size() + m_rows.size());
    QHash<QString, bool> seen{};
    const auto appendUnique = [&merged, &seen](const QVariant& value) {
        const QString key = paginationRowKey(value.toMap());
        if (!key.isEmpty() && seen.contains(key)) {
            return;
        }
        if (!key.isEmpty()) {
            seen.insert(key, true);
        }
        merged.push_back(value);
    };
    for (const QVariant& row : std::as_const(m_pendingFeedRows)) {
        appendUnique(row);
    }
    for (const QVariant& row : std::as_const(m_rows)) {
        appendUnique(row);
    }
    m_rows = std::move(merged);
    m_pendingFeedRows.clear();
    for (QVariant& value : m_rows) {
        QVariantMap row = value.toMap();
        applyReferencePreviewCache(row, m_referencedPreviewCache);
        value = std::move(row);
    }
    applyViewerReactionSnapshotTo(m_rows, m_viewerReactionSnapshot);
    applyReactionOverrides(m_rows, m_reactionOverrides);
    applyFollowingOverrides(m_rows, m_followOverrides);
    publishRowsChanged();
    emit stateChanged();
}

void PresentationBridge::retryAutomatically()
{
    retryCurrent(false);
}

void PresentationBridge::retranslateTransientState()
{
    if (m_signerPhase == QStringLiteral("signed-out")) {
        m_signerStatusText = qtTrId("genycaster.bridge.sign_in_before_enabling_interactions");
    } else if (m_signerPhase == QStringLiteral("checking")) {
        m_signerStatusText = qtTrId("genycaster.runtime.checking_the_protocol_signer_against_the_network");
    } else if (m_signerPhase == QStringLiteral("missing")) {
        m_signerStatusText = qtTrId("genycaster.runtime.interaction_signer_is_not_enabled_yet");
    } else if (m_signerPhase == QStringLiteral("authorization-required")) {
        m_signerStatusText = qtTrId("genycaster.runtime.custody_wallet_approval_is_required_to_enable_interactions");
    } else if (m_signerPhase == QStringLiteral("provisioning")) {
        m_signerStatusText = qtTrId("genycaster.runtime.waiting_for_custody_approval_and_network_confirmation");
    } else if (m_signerPhase == QStringLiteral("ready")) {
        m_signerStatusText = qtTrId("genycaster.runtime.interaction_signing_is_ready");
    } else if (m_signerPhase == QStringLiteral("revoked")) {
        m_signerStatusText = qtTrId("genycaster.runtime.the_protocol_signer_has_been_revoked");
    } else if (m_signerPhase == QStringLiteral("expired")) {
        m_signerStatusText = qtTrId("genycaster.runtime.the_protocol_signer_expired_enable_interactions_again_to_con");
    } else if (m_signerPhase == QStringLiteral("unavailable")) {
        m_signerStatusText = qtTrId("genycaster.runtime.interaction_signing_is_temporarily_unavailable_reading_is_un");
    } else if (m_signerPhase == QStringLiteral("failed")) {
        m_signerStatusText = qtTrId("genycaster.runtime.interaction_signing_could_not_be_verified_safely_reading_is_");
    }

    // Provider errors are ephemeral presentation data. Clearing them on a locale
    // switch prevents a translated message from surviving in the wrong language.
    m_authenticationErrorText.clear();
    m_signerErrorText.clear();
    m_writeErrorText.clear();
    emit authenticationStateChanged();
    emit stateChanged();
}

void PresentationBridge::retryCurrent(const bool allowRecoveryProbe)
{
    if (m_isBusy) {
        return;
    }
    m_allowRecoveryProbeForNextIntent = allowRecoveryProbe;
    m_bufferNextFeedRefresh = m_bufferNewPosts && m_activeView == QStringLiteral("feed")
        && !m_rows.isEmpty();
    if (m_activeView == QStringLiteral("feed") && m_activeFeed == QStringLiteral("channel")) {
        openChannel(m_channelId);
    } else if (m_activeView == QStringLiteral("feed")) {
        selectFeed(m_activeFeed);
    } else if (m_activeView == QStringLiteral("profile")) {
        selectProfileFeed(m_profileFeed);
    } else if (m_activeView == QStringLiteral("cast")) {
        const QString castId = m_detail.value(QStringLiteral("castId")).toString().trimmed();
        if (castId.isEmpty()) {
            m_errorText = qtTrId("genycaster.bridge.that_cast_identifier_is_empty");
            emit stateChanged();
            return;
        }
        beginIntent(qtTrId("genycaster.bridge.reading_cached_cast"));
        emit castRequested(castId, consumeRecoveryProbe());
    } else if (m_activeView == QStringLiteral("followers")) {
        beginIntent(qtTrId("genycaster.bridge.reading_cached_followers"));
        emit socialRequested(
            QStringLiteral("followers"), m_socialFid, {}, consumeRecoveryProbe());
    } else {
        beginIntent(qtTrId("genycaster.bridge.reading_cached_following"));
        emit socialRequested(
            QStringLiteral("following"), m_socialFid, {}, consumeRecoveryProbe());
    }
}

void PresentationBridge::showFeed()
{
    if (m_activeFeed == QStringLiteral("channel")) { openChannel(m_channelId); }
    else { selectFeed(m_activeFeed); }
}

void PresentationBridge::refreshFollowingStories()
{
    const qulonglong viewer = m_isAuthenticated ? m_accountFid : 0U;
    if (viewer != m_followingStoriesViewerFid) {
        m_followingStoriesViewerFid = viewer;
        m_followingStoryProfiles.clear();
        m_followingStoryActivity.clear();
        m_followingStoriesLoaded = false;
        m_followingStoriesLoading = false;
        m_followingStoriesCheckedAtMs = 0;
        m_followingActivityLoaded = false;
        m_followingActivityLoading = false;
        m_followingActivityCheckedAtMs = 0;
        emit followingStoriesChanged();
    }
    if (viewer == 0U || !m_runtimeReady) { return; }
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (!m_followingStoriesLoading &&
        (!m_followingStoriesLoaded || now - m_followingStoriesCheckedAtMs >= 180'000)) {
        m_followingStoriesLoading = true;
        emit followingStoriesRequested(viewer);
    }
    // One bounded shared Following read supplies real recent cast targets.
    // Avoid N per-profile requests and UI-thread ranking work.
    if (!m_followingActivityLoading &&
        (!m_followingActivityLoaded || now - m_followingActivityCheckedAtMs >= 180'000)) {
        m_followingActivityLoading = true;
        emit followingStoryActivitiesRequested(viewer);
    }
}

void PresentationBridge::applyFollowingStoryProfiles(
    const qulonglong viewer, QVariantList profiles, const bool finished, const bool successful)
{
    if (viewer != m_followingStoriesViewerFid || viewer != m_accountFid || !m_isAuthenticated) {
        return;
    }
    if (finished) {
        m_followingStoriesLoading = false;
        m_followingStoriesLoaded = successful;
        if (successful) {
            m_followingStoriesCheckedAtMs = QDateTime::currentMSecsSinceEpoch();
        }
    }
    // Preserve a previously verified following list across transient errors.
    if (!successful && finished) { return; }
    if (m_followingStoryProfiles == profiles) { return; }
    m_followingStoryProfiles = std::move(profiles);
    emit followingStoriesChanged();
}

void PresentationBridge::applyFollowingStoryActivities(
    const qulonglong viewer, QVariantList activities, const bool finished, const bool successful)
{
    if (viewer != m_followingStoriesViewerFid || viewer != m_accountFid
        || !m_isAuthenticated) {
        return;
    }
    if (finished) {
        m_followingActivityLoading = false;
        m_followingActivityLoaded = successful;
        if (successful) {
            m_followingActivityCheckedAtMs = QDateTime::currentMSecsSinceEpoch();
        }
    }
    if (!successful && activities.isEmpty()) { return; }
    bool updated = false;
    for (const auto& value : activities) {
        const QVariantMap item = value.toMap();
        const qulonglong author = item.value(QStringLiteral("fid")).toULongLong();
        const QString castId = canonicalProtocolCastId(
            item.value(QStringLiteral("latestCastId")).toString());
        if (author == 0U || castId.isEmpty()) { continue; }
        const qint64 createdAt = item.value(QStringLiteral("createdAtMs")).toLongLong();
        const auto prior = m_followingStoryActivity.constFind(author);
        if (prior != m_followingStoryActivity.cend()
            && prior->value(QStringLiteral("createdAtMs")).toLongLong() >= createdAt) {
            continue;
        }
        QVariantMap normalized = item;
        normalized.insert(QStringLiteral("latestCastId"), castId);
        m_followingStoryActivity.insert(author, std::move(normalized));
        updated = true;
    }
    if (updated) { emit followingStoriesChanged(); }
}

void PresentationBridge::requestExplorerArt()
{
    // Existing art rows are a cache, not a reason to suppress freshness.
    // Re-entering Visuals requests a new authoritative sample and merges it by
    // cast id/createdAt so the tab can surface newly published collectibles.
    if (m_explorerArtBusy || !m_runtimeReady) {
        return;
    }
    m_explorerArtBusy = true;
    emit stateChanged();
    emit explorerArtRequested();
}

void PresentationBridge::openExternalUrl(const QString& url)
{
    const QUrl parsed{url};
    if (!parsed.isValid() || (parsed.scheme() != QStringLiteral("https") && parsed.scheme() != QStringLiteral("http"))) {
        m_errorText = qtTrId("genycaster.bridge.only_valid_http_s_links_can_be_opened_externally");
        emit stateChanged();
        return;
    }
    if (!QDesktopServices::openUrl(parsed)) {
        m_errorText = qtTrId("genycaster.bridge.the_system_could_not_open_that_link");
        emit stateChanged();
    }
}

void PresentationBridge::openBrowserNativeDownloads()
{
#if defined(Q_OS_WASM)
    // The platform release selector is a first-party browser dialog. Its
    // catalog still verifies published assets; this call conveys no account
    // identity, credentials, FID or native install permission.
    EM_ASM({
        window.__genycasterOpenNativeDownloads?.();
    });
#endif
}

void PresentationBridge::openEmbeddedMedia(const QString& url, const QString& title)
{
    const QUrl parsed{url.trimmed()};
    if (!parsed.isValid() || parsed.scheme() != QStringLiteral("https")
        || parsed.userInfo().size() > 0 || parsed.host().isEmpty()) {
        m_errorText = qtTrId("genycaster.bridge.only_valid_http_s_links_can_be_opened_externally");
        emit stateChanged();
        return;
    }
    emit embeddedMediaRequested(parsed.toString(QUrl::FullyEncoded), title.trimmed());
}

bool PresentationBridge::copyText(const QString& text)
{
    if (text.isEmpty()) {
        return false;
    }
#if defined(Q_OS_WASM)
    // Invoke the browser Clipboard API synchronously inside the user's Copy
    // click gesture. Qt's virtual clipboard may remain local to the WASM
    // canvas and never reach the system clipboard. The browser write is
    // asynchronous but starts while user activation is still valid.
    const QByteArray utf8 = text.toUtf8();
    EM_ASM({
        const payload = UTF8ToString($0);
        // Qt's canvas has no native DOM text selection. Use the browser
        // Clipboard API in the actual user gesture; if it is unavailable or
        // rejects the write, attempt a synchronous DOM copy as a fallback.
        const fallback = () => {
            let field;
            const focused = document.activeElement;
            const selection = document.getSelection();
            const ranges = [];
            if (selection) {
                for (let i = 0; i < selection.rangeCount; ++i)
                    ranges.push(selection.getRangeAt(i).cloneRange());
            }
            try {
                field = document.createElement("textarea");
                field.value = payload;
                field.readOnly = true;
                field.setAttribute("aria-hidden", "true");
                field.style.cssText =
                    "position:fixed;left:-9999px;top:0;opacity:0;font-size:16px";
                document.body.appendChild(field);
                field.focus({preventScroll:true});
                field.select();
                field.setSelectionRange(0, field.value.length);
                return document.execCommand("copy");
            } catch (error) {
                console.warn("[Genycaster] Clipboard fallback failed", error);
                return false;
            } finally {
                if (field) field.remove();
                if (selection) {
                    selection.removeAllRanges();
                    for (const range of ranges) selection.addRange(range);
                }
                if (focused && focused.focus) {
                    try { focused.focus({preventScroll:true}); } catch {}
                }
            }
        };
        const clipboard = navigator.clipboard;
        try {
            if (clipboard && typeof clipboard.writeText === "function") {
                clipboard.writeText(payload).catch(error => {
                    if (!fallback())
                        console.warn("[Genycaster] Clipboard write failed", error);
                });
            } else if (!fallback()) {
                console.warn("[Genycaster] Clipboard permission unavailable");
            }
        } catch (error) {
            if (!fallback())
                console.warn("[Genycaster] Clipboard write failed", error);
        }
    }, utf8.constData());
#endif
    if (QClipboard* const clipboard = QGuiApplication::clipboard(); clipboard != nullptr) {
        clipboard->setText(text);
#if !defined(Q_OS_WASM)
        // A visible success check must be based on native clipboard evidence,
        // not only on a button click or a successful method invocation.
        return clipboard->text() == text;
#endif
    }
#if defined(Q_OS_WASM)
    // Browser Clipboard API is asynchronous. This confirms dispatch only;
    // the Promise above still logs permission/fallback failures.
    return true;
#else
    return false;
#endif
}

#if defined(Q_OS_WASM)
namespace {
QPointer<PresentationBridge> clipboardReceiver;
void registerBrowserEditorFonts()
{
    static bool registered = false;
    if (registered) return;
    registered = true;
    struct Face { const char* family; const char* resource; int weight; };
    constexpr Face faces[] = {
        {"DejaVu Sans", ":/fonts/DejaVuSans.ttf", 400},
        {"DejaVu Sans Mono", ":/fonts/DejaVuSansMono.ttf", 400},
        {"Vazirmatn", ":/qt/qml/Farcaster/Client/assets/fonts/Vazirmatn-Regular.ttf", 400},
        {"Vazirmatn", ":/qt/qml/Farcaster/Client/assets/fonts/Vazirmatn-Medium.ttf", 500},
        {"Vazirmatn", ":/qt/qml/Farcaster/Client/assets/fonts/Vazirmatn-SemiBold.ttf", 600},
        {"Vazirmatn", ":/qt/qml/Farcaster/Client/assets/fonts/Vazirmatn-Bold.ttf", 700},
        {"Vazirmatn", ":/qt/qml/Farcaster/Client/assets/fonts/Vazirmatn-Black.ttf", 900},
        {"Noto Sans Devanagari", ":/qt/qml/Farcaster/Client/assets/fonts/NotoSansDevanagari.ttf", 400}
    };
    for (const auto& face : faces) {
        QFile file(QString::fromLatin1(face.resource));
        if (!file.open(QIODevice::ReadOnly)) continue;
        const QByteArray bytes = file.readAll();
        if (bytes.isEmpty()) continue;
        EM_ASM({
            window.__genycasterSystemEditor?.registerFont(UTF8ToString($0),
                HEAPU8.slice($1, $1 + $2), $3);
        }, face.family, bytes.constData(), bytes.size(), face.weight);
    }
}
}
extern "C" EMSCRIPTEN_KEEPALIVE void genycasterClipboardTextResult(
    const char* request, const char* value, int length, int ok)
{
    if (!clipboardReceiver || !request || length < 0 || length > 1048576) return;
    emit clipboardReceiver->clipboardTextReceived(QString::fromUtf8(request),
        ok && value ? QString::fromUtf8(value, length) : QString{}, ok != 0);
}
extern "C" EMSCRIPTEN_KEEPALIVE void genycasterBrowserEditorSelection(
    const char* request, int start, int end)
{
    if (!clipboardReceiver || !request) return;
    const auto id = QString::fromUtf8(request);
    if (start == -1 && (end == 0 || end == 1))
        emit clipboardReceiver->browserEditorFocusChanged(id, end == 1);
    else if (start == -2 && end == 0)
        emit clipboardReceiver->browserEditorAccepted(id);
    else if (start >= 0 && end >= start && end <= 262144)
        emit clipboardReceiver->browserEditorSelectionChanged(id, start, end);
}
#endif

void PresentationBridge::requestClipboardText(const QString& requestId)
{
    if (requestId.isEmpty() || requestId.size() > 128) return;
#if defined(Q_OS_WASM)
    clipboardReceiver = this;
    const auto request = requestId.toUtf8();
    EM_ASM({
        const token = UTF8ToString($0);
        const reply = (value, ok) => {
            const count = ok ? lengthBytesUTF8(value) : 0;
            const idSize = lengthBytesUTF8(token) + 1;
            const id = _malloc(idSize);
            const ptr = count <= 1048576 && ok ? _malloc(count + 1) : 0;
            try {
                if (!id) return;
                stringToUTF8(token,id,idSize);
                if (ptr) stringToUTF8(value,ptr,count+1);
                Module._genycasterClipboardTextResult(id,ptr,ptr ? count : 0,ptr ? 1 : 0);
            } finally {
                if (ptr) { HEAPU8.fill(0,ptr,ptr+count+1); _free(ptr); }
                if (id) _free(id);
            }
        };
        try {
            if (!window.isSecureContext || !navigator.clipboard?.readText) {
                reply("",false); return;
            }
            // Request synchronously inside the explicit user action, including
            // Safari's transient activation. Never cache or log the payload.
            navigator.clipboard.readText().then(text => reply(text,true),
                                               () => reply("",false));
        } catch (_) { reply("",false); }
    }, request.constData());
#else
    const auto* clipboard = QGuiApplication::clipboard();
    emit clipboardTextReceived(requestId, clipboard ? clipboard->text() : QString{},
                               clipboard != nullptr);
#endif
}

bool PresentationBridge::openBrowserTextEditor(const QString& requestId, QString text,
                                                const QVariantMap& options)
{
#if defined(Q_OS_WASM)
    if (requestId.isEmpty() || requestId.size() > 128 || text.size() > 262144)
        return false;
    registerBrowserEditorFonts();
    clipboardReceiver = this;
    const auto request = requestId.toUtf8();
    auto value = text.toUtf8();
    text.fill(QChar{});
    const auto config = QJsonDocument::fromVariant(options).toJson(QJsonDocument::Compact);
    const bool opened = EM_ASM_INT({
        const adapter = window.__genycasterSystemEditor;
        if (!adapter) return 0;
        return adapter.open(UTF8ToString($0),UTF8ToString($1,$2),
            JSON.parse(UTF8ToString($3)),(token,value,ok)=>{
                const count=ok?lengthBytesUTF8(value):0;
                const idSize=lengthBytesUTF8(token)+1;
                const id=_malloc(idSize);
                const ptr=ok&&count<=1048576?_malloc(count+1):0;
                try {
                    if(!id)return;
                    stringToUTF8(token,id,idSize);
                    if(ptr)stringToUTF8(value,ptr,count+1);
                    Module._genycasterClipboardTextResult(id,ptr,ptr?count:0,ptr?1:0);
                } finally {
                    if(ptr){HEAPU8.fill(0,ptr,ptr+count+1);_free(ptr);}
                    if(id)_free(id);
                }
            },(token,start,end)=>{
                const size=lengthBytesUTF8(token)+1;
                const id=_malloc(size);
                if(!id)return;
                try {
                    stringToUTF8(token,id,size);
                    Module._genycasterBrowserEditorSelection(id,start,end);
                } finally { _free(id); }
            })?1:0;
    }, request.constData(),value.constData(),value.size(),config.constData()) != 0;
    value.fill('\0');
    return opened;
#else
    Q_UNUSED(requestId);
    Q_UNUSED(text);
    Q_UNUSED(options);
    return false;
#endif
}

QVariantMap PresentationBridge::browserEditorGeometry(QObject* editor, QObject* overlay) const
{
    const auto* item = qobject_cast<QQuickItem*>(editor);
    if (!item || !item->window() || !item->isVisible() || !item->isEnabled())
        return {};
    // TextInput/TextEdit may expose text/caret bounds from boundingRect().
    // The browser hit target must follow the actual layout box instead.
    const auto layoutRect = [](const QQuickItem* target) {
        return target->mapRectToScene(QRectF(0, 0, target->width(), target->height()));
    };
    const auto rect = layoutRect(item);
    QRectF clip(0, 0, item->window()->width(), item->window()->height());
    if (item->opacity() < 0.99) return {};
    for (auto* parent = item->parentItem(); parent; parent = parent->parentItem()) {
        if (parent->opacity() < 0.99)
            return {};
        if (parent->clip())
            clip = clip.intersected(layoutRect(parent));
    }
    clip = clip.intersected(rect);
    if (clip.isEmpty()) return {};
    // Shell chrome is not a popup, but still owns its stacking lane.
    // A marked sibling above this item's branch may cover the DOM target.
    // Clip edge-spanning chrome; use the Qt fallback for partial obstructions
    // that cannot be represented by one rectangular hit target.
    for (const QQuickItem* branch = item; branch && branch->parentItem();
         branch = branch->parentItem()) {
        bool afterBranch = false;
        for (const auto* sibling : branch->parentItem()->childItems()) {
            if (sibling == branch) { afterBranch = true; continue; }
            if (!sibling->property("browserEditorOccludes").toBool()
                || !sibling->isVisible() || sibling->opacity() <= 0
                || sibling->z() < branch->z()
                || (sibling->z() == branch->z() && !afterBranch)) continue;
            const auto obstruction = layoutRect(sibling);
            if (!obstruction.intersects(clip)) continue;
            if (obstruction.left() <= clip.left() && obstruction.right() >= clip.right()) {
                if (obstruction.top() <= clip.top()) clip.setTop(obstruction.bottom());
                else if (obstruction.bottom() >= clip.bottom()) clip.setBottom(obstruction.top());
                else return {};
            } else {
                return {};
            }
            if (clip.isEmpty()) return {};
        }
    }
    // DOM fields cannot use Qt's popup stacking automatically. Suppress
    // underlying input targets while a higher popup/dimmer covers them.
    if (const auto* layer = qobject_cast<QQuickItem*>(overlay)) {
        const QQuickItem* branch = item;
        while (branch && branch->parentItem() != layer) branch = branch->parentItem();
        const auto children = layer->childItems();
        const qsizetype branchIndex = children.indexOf(const_cast<QQuickItem*>(branch));
        for (qsizetype i = 0; i < children.size(); ++i) {
            const auto* sibling = children.at(i);
            if (sibling == branch || !sibling->isVisible() || sibling->opacity() <= 0
                || sibling->property("browserEditorOverlayHost").toBool())
                continue;
            if (branch && (sibling->z() < branch->z()
                        || (sibling->z() == branch->z() && i < branchIndex))) continue;
            if (layoutRect(sibling).intersects(clip))
                return {};
        }
    }
    return {{QStringLiteral("x"), rect.x()}, {QStringLiteral("y"), rect.y()},
        {QStringLiteral("width"), rect.width()}, {QStringLiteral("height"), rect.height()},
        {QStringLiteral("clipX"), clip.x()}, {QStringLiteral("clipY"), clip.y()},
        {QStringLiteral("clipWidth"), clip.width()}, {QStringLiteral("clipHeight"), clip.height()},
        {QStringLiteral("windowWidth"), item->window()->width()},
        {QStringLiteral("windowHeight"), item->window()->height()}};
}

bool PresentationBridge::syncBrowserTextEditor(const QString& requestId, QString text,
                                               const QVariantMap& options)
{
#if defined(Q_OS_WASM)
    if (requestId.isEmpty() || requestId.size() > 128 || text.size() > 262144) return false;
    const auto request=requestId.toUtf8();
    auto value=text.toUtf8();
    text.fill(QChar{});
    const auto config=QJsonDocument::fromVariant(options).toJson(QJsonDocument::Compact);
    const bool ready = EM_ASM_INT({
        return window.__genycasterSystemEditor?.sync(UTF8ToString($0),
            UTF8ToString($1,$2),JSON.parse(UTF8ToString($3))) ? 1 : 0;
    },request.constData(),value.constData(),value.size(),config.constData()) != 0;
    value.fill('\0');
    return ready;
#else
    Q_UNUSED(requestId);
    Q_UNUSED(text);
    Q_UNUSED(options);
    return false;
#endif
}

void PresentationBridge::cancelBrowserTextEditor(const QString& requestId)
{
#if defined(Q_OS_WASM)
    const auto request=requestId.toUtf8();
    EM_ASM({window.__genycasterSystemEditor?.cancel(UTF8ToString($0));},request.constData());
#else
    Q_UNUSED(requestId);
#endif
}

void PresentationBridge::commitBrowserEditorText(QObject* editor, const QString& text,
                                                   const int replaceLength)
{
    if (!editor
#if !defined(Q_OS_WASM)
        || !editor->property("activeFocus").toBool()
#endif
        || !editor->property("enabled").toBool() || !editor->property("visible").toBool()
        || editor->property("readOnly").toBool() || text.size() > 262144
        || replaceLength < 0
        || replaceLength > editor->property("length").toInt() - editor->property("cursorPosition").toInt())
        return;
    // Use the same native IME transaction as Qt's platform input context:
    // one undoable plain-text change, with validators and textEdited intact.
    QInputMethodEvent event;
    event.setCommitString(text, 0, replaceLength);
    QCoreApplication::sendEvent(editor, &event);
}

namespace {
[[nodiscard]] QString shareHash(const QString& candidate)
{
    static const QRegularExpression pattern{QStringLiteral("^0x[0-9a-fA-F]{40}$")};
    QString normalized = candidate.trimmed().toLower();
    if (!normalized.startsWith(QStringLiteral("0x"))) {
        normalized.prepend(QStringLiteral("0x"));
    }
    return pattern.match(normalized).hasMatch() ? normalized : QString{};
}

[[nodiscard]] QString shareUsername(const QString& candidate)
{
    static const QRegularExpression pattern{QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._-]{0,63}$")};
    const QString normalized = candidate.trimmed();
    return pattern.match(normalized).hasMatch() ? normalized : QString{};
}
}

QString PresentationBridge::publicShareBaseUrl() const
{
    // The current HTTPS browser origin is the permalink authority in WASM.
    QString configured{};
#if defined(Q_OS_WASM)
    if (const char* const origin = emscripten_run_script_string("window.location.origin");
        origin != nullptr) {
        configured = QString::fromUtf8(origin);
    }
#else
    // Native deployment configuration is independent of read providers.
    configured = qEnvironmentVariable("GENYCASTER_PUBLIC_BASE_URL").trimmed();
    if (configured.isEmpty() && m_settings != nullptr) {
        configured = m_settings->value(QStringLiteral("sharing/publicBaseUrl")).toString().trimmed();
    }
#if defined(GENYCASTER_DEFAULT_PUBLIC_BASE_URL)
    if (configured.isEmpty()) {
        configured = QString::fromUtf8(GENYCASTER_DEFAULT_PUBLIC_BASE_URL);
    }
#endif
    if (configured.isEmpty())
        configured = QString::fromLatin1(genycaster::deployment::publicOrigin.data());
#endif
    QUrl base{configured, QUrl::StrictMode};
    if (!base.isValid() || base.scheme() != QStringLiteral("https")
        || base.host().isEmpty() || !base.userInfo().isEmpty()
        || base.hasQuery() || base.hasFragment()) {
        return {};
    }
    QString path = base.path();
    if (path.isEmpty()) path = QStringLiteral("/");
    if (!path.startsWith(QLatin1Char('/'))) return {};
    if (!path.endsWith(QLatin1Char('/'))) path += QLatin1Char('/');
    base.setPath(path);
    return base.toString(QUrl::FullyEncoded);
}

QString PresentationBridge::castShareUrl(const QString& castId) const
{
    const QString hash = shareHash(castId);
    if (hash.isEmpty()) return {};
    const QString base = publicShareBaseUrl();
    return base.isEmpty() ? QString{} : base + QStringLiteral("?cast=") + hash;
}

QString PresentationBridge::profileShareUrl(const qulonglong fid) const
{
    if (fid == 0) return {};
    const QString base = publicShareBaseUrl();
    return base.isEmpty() ? QString{} : base + QStringLiteral("?profile=") + QString::number(fid);
}

QString PresentationBridge::farcasterCastUri(const QString& castId, const qulonglong fid) const
{
    const QString hash = shareHash(castId);
    if (hash.isEmpty() || fid == 0) return {};
    return QStringLiteral("farcaster://") + QString::number(fid) + QStringLiteral("/") + hash;
}

QString PresentationBridge::farcasterProfileUri(const qulonglong fid) const
{
    return fid == 0 ? QString{} : QStringLiteral("farcaster://") + QString::number(fid);
}

QString PresentationBridge::farcasterWebCastUrl(const QString& castId, const QString& username) const
{
    const QString hash = shareHash(castId);
    const QString handle = shareUsername(username);
    if (hash.isEmpty()) return {};
    if (handle.isEmpty())
        return QStringLiteral("https://farcaster.xyz/~/conversations/") + hash;
    return QStringLiteral("https://farcaster.xyz/") + handle + QStringLiteral("/") + hash;
}

QString PresentationBridge::farcasterWebProfileUrl(const QString& username) const
{
    const QString handle = shareUsername(username);
    return handle.isEmpty() ? QString{} : QStringLiteral("https://farcaster.xyz/") + handle;
}

QString PresentationBridge::quorumCastUri(const QString& castId) const
{
    const QString hash = shareHash(castId);
    if (hash.isEmpty()) return {};
    // Source-verified route: Quorum Expo app.json declares "quorummobile",
    // app/feed.tsx forwards castHashPrefix to the Farcaster feed thread view.
    return QStringLiteral("quorummobile://feed?castHashPrefix=") + hash;
}

#if defined(Q_OS_WASM)
// Use a top-level, user-gesture-initiated navigation on mobile browsers:
// QDesktopServices may use a new tab, which often bypasses mobile Universal
// Link / Android App Link dispatch. Desktop browsers keep their existing tab.
static void openBrowserUniversalClientLink(const QString& url)
{
    const QByteArray encoded = url.toUtf8();
    EM_ASM({
        const href = UTF8ToString($0);
        const ua = navigator.userAgent || '';
        const mobile = /Android|iPhone|iPad|iPod/i.test(ua)
            || (/Macintosh/i.test(ua) && navigator.maxTouchPoints > 1);
        if (mobile)
            window.location.assign(href);
        else
            window.open(href, '_blank', 'noopener');
    }, encoded.constData());
}
#endif

void PresentationBridge::openFarcasterCast(const QString& castId, const QString& username)
{
    // Farcaster HTTPS cast URLs serve as universal/app links on supported
    // phones and exact-cast browser fallbacks without client-specific schemes.
    const QString url = farcasterWebCastUrl(castId, username);
    if (url.isEmpty()) return;
#if defined(Q_OS_WASM)
    openBrowserUniversalClientLink(url);
#else
    openExternalUrl(url);
#endif
}

void PresentationBridge::openFarcasterProfile(const QString& username)
{
    const QString url = farcasterWebProfileUrl(username);
    if (url.isEmpty()) return;
#if defined(Q_OS_WASM)
    openBrowserUniversalClientLink(url);
#else
    openExternalUrl(url);
#endif
}

void PresentationBridge::openQuorumCast(const QString& castId)
{
    const QString appUri = quorumCastUri(castId);
    if (appUri.isEmpty()) return;
    // Quorum has a verified quorummobile://feed route, but no verified web
    // permalink that preserves this cast hash. The fallback is its web app
    // landing page, not a fabricated conversation deep link.
    const QString webUrl = QStringLiteral("https://app.quorummessenger.com/");
#if defined(Q_OS_WASM)
    const QByteArray appUtf8 = appUri.toUtf8();
    const QByteArray webUtf8 = webUrl.toUtf8();
    EM_ASM({
        const appUrl = UTF8ToString($0);
        const fallback = UTF8ToString($1);
        const ua = navigator.userAgent || '';
        const onPhone = /Android|iPhone|iPad|iPod/i.test(ua)
            || (/Macintosh/i.test(ua) && navigator.maxTouchPoints > 1);
        if (!onPhone) {
            window.location.assign(fallback);
            return;
        }

        // Browsers cannot query whether another app is installed. Try the
        // registered scheme from this user gesture, then fall back only if
        // the Genycaster page never became hidden. Never open two tabs.
        let appOpened = false;
        const markHidden = () => {
            if (document.hidden) appOpened = true;
        };
        const markPageLeft = () => { appOpened = true; };
        document.addEventListener('visibilitychange', markHidden);
        window.addEventListener('pagehide', markPageLeft, {once: true});
        const cleanup = () => {
            document.removeEventListener('visibilitychange', markHidden);
            window.removeEventListener('pagehide', markPageLeft);
        };
        window.setTimeout(() => {
            cleanup();
            if (!appOpened && !document.hidden)
                window.location.assign(fallback);
        }, 1800);
        try {
            window.location.assign(appUrl);
        } catch (_) {
            cleanup();
            window.location.assign(fallback);
        }
    }, appUtf8.constData(), webUtf8.constData());
#else
    // Qt only reports whether opening the URI was dispatched, not whether a
    // target app is installed. If the OS reports failure use the known web
    // fallback, never show a dead-end error as the sole outcome.
    if (!QDesktopServices::openUrl(QUrl{appUri})) {
        openExternalUrl(webUrl);
    }
#endif
}

void PresentationBridge::shareUrl(const QString& url)
{
    const QUrl parsed{url, QUrl::StrictMode};
    if (!parsed.isValid() || parsed.scheme() != QStringLiteral("https")
        || parsed.host().isEmpty() || !parsed.userInfo().isEmpty()) return;
#if defined(Q_OS_WASM)
    const QByteArray utf8 = url.toUtf8();
    EM_ASM({
        const shared = UTF8ToString($0);
        if (navigator.share) {
            navigator.share({url: shared}).catch(error => {
                if (error?.name !== "AbortError" && navigator.clipboard)
                    navigator.clipboard.writeText(shared).catch(() => {});
            });
        } else if (navigator.clipboard) {
            navigator.clipboard.writeText(shared).catch(() => {});
        }
    }, utf8.constData());
#elif defined(Q_OS_ANDROID)
    QNativeInterface::QAndroidApplication::runOnAndroidMainThread([url] {
        const QJniObject context = QNativeInterface::QAndroidApplication::context();
        const auto action = QJniObject::fromString(QStringLiteral("android.intent.action.SEND"));
        QJniObject intent("android/content/Intent", "(Ljava/lang/String;)V", action.object<jstring>());
        const auto mime = QJniObject::fromString(QStringLiteral("text/plain"));
        const auto key = QJniObject::fromString(QStringLiteral("android.intent.extra.TEXT"));
        const auto link = QJniObject::fromString(url);
        intent.callMethod<QJniObject>("setType", "(Ljava/lang/String;)Landroid/content/Intent;", mime.object());
        intent.callMethod<QJniObject>("putExtra", "(Ljava/lang/String;Ljava/lang/String;)Landroid/content/Intent;",
                                      key.object(), link.object());
        auto chooser = QJniObject::callStaticMethod<QJniObject>("android/content/Intent", "createChooser",
            "(Landroid/content/Intent;Ljava/lang/CharSequence;)Landroid/content/Intent;", intent.object(), static_cast<jobject>(nullptr));
        if (!QNativeInterface::QAndroidApplication::isActivityContext())
            chooser.callMethod<QJniObject>("addFlags", "(I)Landroid/content/Intent;", jint{0x10000000});
        context.callMethod<void>("startActivity", "(Landroid/content/Intent;)V", chooser.object());
    });
#elif defined(Q_OS_IOS)
    const QByteArray encoded = parsed.toEncoded(QUrl::FullyEncoded);
    if (!genycaster_ios_share_url(encoded.constData()))
        copyText(url);
#else
    // Desktop and native Qt platforms without a share-sheet adapter remain
    // functional via the clipboard. Never claim that a native sheet appeared.
    copyText(url);
#endif
}

namespace {
struct CastLinkRoute {
    QString prefix;
    QString authorHint;
    bool ambiguous{false};
};

[[nodiscard]] CastLinkRoute parseCastLink(const QUrl& url)
{
    if (!url.isValid() || !url.userInfo().isEmpty() || url.hasFragment()) return {};
    const auto host = url.host();
    const bool webLink = !host.isEmpty()
        && (url.scheme() == QStringLiteral("https") || url.scheme() == QStringLiteral("http"));
    const bool quorumLink = url.scheme() == QStringLiteral("quorummobile")
        && host == QStringLiteral("feed");
    if (!webLink && !quorumLink) return {};
    const QStringList parts = url.path().split(QLatin1Char('/'), Qt::SkipEmptyParts);
    QString prefix;
    QString authorHint;
    bool ambiguous = false;
    const auto acceptCandidate = [&](const QString& candidate) {
        const auto hash = castHashPrefix(candidate);
        if (hash.isEmpty()) return;
        if (!prefix.isEmpty() && prefix != hash) ambiguous = true;
        else prefix = hash;
    };
    if (webLink && !parts.isEmpty()) {
        // Only a complete path segment is eligible. Never search inside
        // an unrelated word or a longer hash.
        for (const auto& part : parts) acceptCandidate(part);
        if (parts.size() >= 2 && castHashPrefix(parts.last()) == prefix
            && !prefix.isEmpty()) {
            const auto previous = parts[parts.size() - 2];
            const auto lower = previous.toLower();
            if (lower != QStringLiteral("cast") && lower != QStringLiteral("casts")
                && lower != QStringLiteral("post") && lower != QStringLiteral("posts")
                && lower != QStringLiteral("conversations") && lower != QStringLiteral("conversation")
                && lower != QStringLiteral("thread") && lower != QStringLiteral("threads")
                && castHashPrefix(previous).isEmpty()) {
                authorHint = shareUsername(previous);
            }
        }
    }
    const QUrlQuery query{url};
    for (const auto& item : query.queryItems()) {
        if (item.first.compare(QStringLiteral("cast"), Qt::CaseInsensitive) == 0
            || item.first.compare(QStringLiteral("castHash"), Qt::CaseInsensitive) == 0
            || item.first.compare(QStringLiteral("castHashPrefix"), Qt::CaseInsensitive) == 0
            || item.first.compare(QStringLiteral("hash"), Qt::CaseInsensitive) == 0) {
            acceptCandidate(item.second);
        }
    }
    if (ambiguous) return {{}, {}, true};
    return {prefix, authorHint, false};
}
}

QVariantMap PresentationBridge::requestCastLinkPreview(const QString& input)
{
    const auto route = parseCastLink(QUrl{input.trimmed(), QUrl::StrictMode});
    if (route.prefix.isEmpty()) return {};
    const QString key = (nativeCustodyAccount() ? QStringLiteral("native:") : QStringLiteral("farcaster:"))
        + route.authorHint.toLower() + QLatin1Char(':') + route.prefix;
    if (const auto it = m_castLinkPreviews.constFind(key); it != m_castLinkPreviews.cend()) {
        const auto failedAt = it.value().value(QStringLiteral("failedAt")).toLongLong();
        if (!failedAt || QDateTime::currentMSecsSinceEpoch() - failedAt < 60'000) {
            auto preview = it.value();
            preview.insert(QStringLiteral("lookupKey"), key);
            return preview;
        }
        m_castLinkPreviews.remove(key);
    }
    QVariantMap lookup{{QStringLiteral("lookupKey"), key}};
    if (m_castLinkPreviewPending.contains(key)) return lookup;
    if (m_castLinkPreviewPending.size() >= 8) {
        lookup.insert(QStringLiteral("deferred"), true);
        return lookup;
    }
    m_castLinkPreviewPending.insert(key);
    emit castLinkPreviewRequested(key, route.authorHint, route.prefix);
    return lookup;
}

void PresentationBridge::completeCastLinkPreview(const QString& key, QVariantMap preview)
{
    if (!m_castLinkPreviewPending.remove(key)) return;
    if (m_castLinkPreviews.size() >= 256) m_castLinkPreviews.clear();
    if (preview.isEmpty()) preview.insert(QStringLiteral("failedAt"), QDateTime::currentMSecsSinceEpoch());
    m_castLinkPreviews.insert(key, preview);
    emit castLinkPreviewChanged(key);
}

bool PresentationBridge::openSharedLink(const QString& input)
{
    const QUrl url{input.trimmed(), QUrl::StrictMode};
    if (!url.isValid() || !url.userInfo().isEmpty() || url.hasFragment()) return false;
    // Profile-only numeric links require the active deployment origin. Cast
    // recognition below is independent of the sharing origin.
    const QUrl base{publicShareBaseUrl(), QUrl::StrictMode};
    const QString rootPath = base.path();
    const QString canonicalPath = rootPath.isEmpty() ? QStringLiteral("/") : rootPath;
    const QString htmlPath = canonicalPath + QStringLiteral("farcaster_client.html");
    const bool basePathMatches = url.path() == canonicalPath
        || (canonicalPath.endsWith(QLatin1Char('/'))
            && url.path() == canonicalPath.left(canonicalPath.size() - 1));
    if (base.isValid() && !base.host().isEmpty()
        && url.scheme() == base.scheme() && url.host() == base.host()
        && url.port(443) == base.port(443)
        && (basePathMatches || url.path() == htmlPath)) {
        const QUrlQuery query{url};
        if (query.hasQueryItem(QStringLiteral("profile")) && !query.hasQueryItem(QStringLiteral("cast"))) {
            bool ok = false;
            const qulonglong fid = query.queryItemValue(QStringLiteral("profile")).toULongLong(&ok);
            if (!ok || fid == 0) return false;
            openProfileFid(fid);
            return true;
        }
    }
    if (url.scheme() == QStringLiteral("farcaster")) {
        // QUrl can canonicalize a numeric URI authority as an IPv4 address.
        // Parse the validated protocol FID from the original exact URI.
        static const QRegularExpression route{
            QStringLiteral("^farcaster://([1-9][0-9]*)(?:/(0x[0-9a-fA-F]{40}))?$"),
            QRegularExpression::CaseInsensitiveOption};
        const QRegularExpressionMatch match = route.match(input.trimmed());
        if (!match.hasMatch()) return false;
        bool ok = false;
        const qulonglong fid = match.captured(1).toULongLong(&ok);
        if (!ok || fid == 0) return false;
        if (match.captured(2).isEmpty()) {
            openProfileFid(fid);
            return true;
        }
        const QString hash = shareHash(match.captured(2));
        if (hash.isEmpty()) return false;
        openCast(hash);
        return true;
    }
    const auto host = url.host();
    const bool webLink = !host.isEmpty()
        && (url.scheme() == QStringLiteral("https") || url.scheme() == QStringLiteral("http"));
    const bool quorumLink = url.scheme() == QStringLiteral("quorummobile")
        && host == QStringLiteral("feed");
    if (webLink || quorumLink) {
        const QStringList parts = url.path().split(QLatin1Char('/'), Qt::SkipEmptyParts);
        const QUrlQuery query{url};
        const auto route = parseCastLink(url);
        if (route.ambiguous) return false;
        const auto& prefix = route.prefix;
        const auto& authorHint = route.authorHint;
        if (!prefix.isEmpty()) {
            const QString key = (nativeCustodyAccount() ? QStringLiteral("native:") : QStringLiteral("farcaster:"))
                + authorHint.toLower() + QLatin1Char(':') + prefix;
            const auto cachedHash = shareHash(m_castLinkPreviews.value(key).value(QStringLiteral("castId")).toString());
            if (!cachedHash.isEmpty() && cachedHash.startsWith(prefix)) {
                openCast(cachedHash);
                return true;
            }
            if (prefix.size() == 42) {
                openCast(prefix);
                return true;
            }
            beginIntent(tr("Resolving cast link…"));
            // Supply only the protocol identifier and optional author hint,
            // never the pasted web origin or arbitrary URL to the reader.
            emit castPermalinkRequested(authorHint, prefix, m_permalinkGeneration);
            return true;
        }
        // A bare username path has no protocol identifier. Retain the
        // legacy profile-only behavior without using it to classify casts.
        if (webLink && url.scheme() == QStringLiteral("https") && url.port(443) == 443
            && parts.size() == 1 && !shareUsername(parts.first()).isEmpty()
            && !query.hasQueryItem(QStringLiteral("cast"))
            && !parts.first().startsWith(QStringLiteral("0x"), Qt::CaseInsensitive)
            && (host == QStringLiteral("farcaster.xyz") || host == QStringLiteral("www.farcaster.xyz")
                || host == QStringLiteral("warpcast.com") || host == QStringLiteral("www.warpcast.com"))) {
            openProfileUsername(parts.first());
            return true;
        }
    }
    return false;
}

void PresentationBridge::completeCastPermalink(qulonglong generation, const QString& prefix, const QString& hash)
{
    if (generation != m_permalinkGeneration) return;
    const auto canonical = shareHash(hash);
    if (canonical.isEmpty() || !canonical.startsWith(prefix, Qt::CaseInsensitive)) {
        m_isBusy = false;
        m_errorText = tr("Unable to resolve this cast link.");
        m_statusText.clear();
        emit stateChanged();
        return;
    }
    if (m_activeView == QStringLiteral("cast")
        && m_currentCastId.compare(canonical, Qt::CaseInsensitive) == 0) {
        m_isBusy = false;
        m_statusText.clear();
        emit stateChanged();
        return;
    }
    openCast(canonical);
}

QString PresentationBridge::contextualReactionIcon(const QString& text) const
{
    return resolveContextualReaction(text);
}

bool PresentationBridge::acceptLegalConsent(
    const bool termsAccepted,
    const bool privacyAcknowledged,
    const bool reviewCompleted)
{
    if (m_legalConsentAccepted) {
        return true;
    }
    if (!termsAccepted || !privacyAcknowledged || !reviewCompleted) {
        return false;
    }

    m_legalConsentAccepted = true;
    if (m_settings != nullptr) {
        m_settings->setValue(QStringLiteral("setup/legalConsentVersion"), kLegalConsentVersion);
        m_settings->setValue(QStringLiteral("setup/legalConsentAcceptedAtUtc"),
                             QDateTime::currentDateTimeUtc().toString(Qt::ISODate));
        m_settings->setValue(QStringLiteral("setup/legalTermsUrl"),
                             (QString::fromUtf8(genycaster::deployment::companyOrigin.data()) + QStringLiteral("/terms-of-use")));
        m_settings->setValue(QStringLiteral("setup/legalPrivacyUrl"),
                             (QString::fromUtf8(genycaster::deployment::companyOrigin.data()) + QStringLiteral("/privacy")));
        m_settings->sync();
    }
    emit setupStateChanged();
    return true;
}

void PresentationBridge::completeInitialSetup()
{
    // Browser setup previously allowed guest completion; all platforms now
    // require one authenticated account before unlocking the application.
    if (!m_isAuthenticated || !m_legalConsentAccepted
        || (m_initialSetupCompleted && !m_showSetupAfterSignOut)) return;
    m_initialSetupCompleted = true;
    m_showSetupAfterSignOut = false;
    if (m_settings != nullptr) {
        m_settings->remove(QStringLiteral("setup/showAfterSignOut"));
        m_settings->setValue(QStringLiteral("setup/onboardingVersion"), kInitialSetupVersion);
        m_settings->remove(QStringLiteral("setup/initialSetupCompleted"));
        m_settings->sync();
    }
    emit setupStateChanged();
}

void PresentationBridge::resetInitialSetupProgress()
{
    m_initialSetupCompleted = false;
    if (m_settings != nullptr) {
        m_settings->remove(QStringLiteral("setup/onboardingVersion"));
        m_settings->remove(QStringLiteral("setup/initialSetupCompleted"));
        m_settings->sync();
    }
}

QVariantMap PresentationBridge::setupConnections() const
{
    return m_setupConnections;
}

void PresentationBridge::checkSetupConnections()
{
    if (m_runtimeReady && !m_isAuthenticated) {
        emit setupConnectionCheckRequested();
    }
}

void PresentationBridge::applySetupConnection(
    const QString& service, QString state, const int elapsedMs)
{
    const QVariantMap result{{QStringLiteral("state"), std::move(state)},
                             {QStringLiteral("elapsedMs"), elapsedMs}};
    if (m_setupConnections.value(service).toMap() != result) {
        m_setupConnections.insert(service, result);
        emit setupConnectionsChanged();
    }
}

void PresentationBridge::beginSignIn()
{
    if (!m_legalConsentAccepted) {
        m_authenticationErrorText = qtTrId("genycaster.setup.legal_required_before_sign_in");
        emit authenticationStateChanged();
        emit stateChanged();
        return;
    }
    if (!m_runtimeReady) {
        m_authenticationErrorText = qtTrId("genycaster.bridge.the_local_runtime_is_still_starting");
        emit authenticationStateChanged();
        emit stateChanged();
        return;
    }
    if (!m_authenticationAvailable) {
        m_authenticationErrorText = qtTrId(
            "genycaster.bridge.sign_in_is_not_configured_guest_reading_remains_available");
        emit authenticationStateChanged();
        emit stateChanged();
        return;
    }
    m_authenticationRoute = QStringLiteral("openproof");
    m_authenticationErrorText.clear();
    emit authenticationStateChanged();
    emit signInRequested(m_authenticationRoute);
}

void PresentationBridge::beginFarcasterSignIn()
{
    if (!m_legalConsentAccepted) {
        m_authenticationErrorText = qtTrId("genycaster.setup.legal_required_before_sign_in");
        emit authenticationStateChanged();
        emit stateChanged();
        return;
    }
    if (!m_runtimeReady) {
        m_authenticationErrorText = qtTrId("genycaster.bridge.the_local_runtime_is_still_starting");
        emit authenticationStateChanged();
        emit stateChanged();
        return;
    }
    if (!m_authenticationAvailable) {
        m_authenticationErrorText = qtTrId(
            "genycaster.bridge.sign_in_is_not_configured_guest_reading_remains_available");
        emit authenticationStateChanged();
        emit stateChanged();
        return;
    }
    m_authenticationRoute = QStringLiteral("farcaster");
    m_authenticationErrorText.clear();
    emit authenticationStateChanged();
    emit signInRequested(m_authenticationRoute);
}

void PresentationBridge::beginRecoverySetup()
{
    // Recovery is an explicit user action, also available when a guest
    // reopens Setup after completing onboarding. Never silently discard it
    // merely because the onboarding-completed flag was persisted.
    if (!m_legalConsentAccepted) {
        applyAuthenticationError(qtTrId("genycaster.setup.legal_required_before_sign_in"));
        return;
    }
    if (!m_runtimeReady) {
        applyAuthenticationError(qtTrId("genycaster.bridge.the_local_runtime_is_still_starting"));
        return;
    }
    if (m_isAuthenticated) {
        applyAuthenticationError(qtTrId("genycaster.setup.recovery_failed_retry"));
        return;
    }
    // A second tap while the in-page browser recovery is already open is
    // not an authentication failure. Keep the original one-shot ceremony.
    if (authenticationBusy()) return;
    m_authenticationRoute = QStringLiteral("recovery");
    m_authenticationErrorText.clear();
    emit authenticationStateChanged();
    emit signInRequested(QStringLiteral("recovery"));
}

void PresentationBridge::beginBrowserProtocolSetup(QString protocol,
                                                    const bool createAccount)
{
#if defined(Q_OS_WASM)
    if (protocol != QStringLiteral("hypersnap-v2")
        && protocol != QStringLiteral("farcaster-snapchain")) {
        applyAuthenticationError(qtTrId("genycaster.setup.recovery_failed_retry"));
        return;
    }
    if (!m_legalConsentAccepted || !m_runtimeReady || m_isAuthenticated) {
        applyAuthenticationError(!m_legalConsentAccepted
            ? qtTrId("genycaster.setup.legal_required_before_sign_in")
            : !m_runtimeReady
              ? qtTrId("genycaster.bridge.the_local_runtime_is_still_starting")
              : qtTrId("genycaster.setup.recovery_failed_retry"));
        return;
    }
    if (authenticationBusy()) return;
    m_authenticationRoute = createAccount
        ? QStringLiteral("browser-protocol-create")
        : QStringLiteral("browser-protocol-recovery");
    m_authenticationErrorText.clear();
    emit authenticationStateChanged();
    emit browserProtocolSetupRequested(std::move(protocol), createAccount);
#else
    Q_UNUSED(protocol);
    Q_UNUSED(createAccount);
    applyAuthenticationError(qtTrId("genycaster.setup.recovery_failed_retry"));
#endif
}

void PresentationBridge::beginNativeHyperSnapRecoverySetup(
    QString recoveryWords, const bool authorizeSigner)
{
    m_hyperSnapRecoveryRequest = true;
    m_hyperSnapRecoverySignerConsent = authorizeSigner;
    beginNativeRecoverySetup(std::move(recoveryWords));
    m_hyperSnapRecoverySignerConsent = false;
    m_hyperSnapRecoveryRequest = false;
}

void PresentationBridge::beginNativeFarcasterRecoverySetup(
    QString recoveryWords, const bool authorizeSigner)
{
    m_farcasterRecoveryRequest = true;
    m_farcasterRecoverySignerConsent = authorizeSigner;
    beginNativeRecoverySetup(std::move(recoveryWords));
    m_farcasterRecoverySignerConsent = false;
    m_farcasterRecoveryRequest = false;
}

void PresentationBridge::beginNativeRecoverySetup(QString recoveryWords)
{
    // Count without allocating another copy of sensitive recovery material.
    // Farcaster legacy custody may use 12 BIP39 words; HyperSnap remains 24.
    if (!m_legalConsentAccepted || !m_runtimeReady || m_isAuthenticated
        || authenticationBusy() || recoveryWords.size() > 4095
        || !validRecoveryWordCount(recoveryWords, m_farcasterRecoveryRequest)) {
        recoveryWords.fill(QChar{char16_t{0}});
        if (!m_legalConsentAccepted)
            applyAuthenticationError(qtTrId("genycaster.setup.legal_required_before_sign_in"));
        else if (!m_runtimeReady)
            applyAuthenticationError(qtTrId("genycaster.bridge.the_local_runtime_is_still_starting"));
        else
            applyAuthenticationError(qtTrId("genycaster.setup.recovery_failed_retry"));
        return;
    }
    m_authenticationRoute = m_hyperSnapRecoveryRequest
        ? QStringLiteral("hypersnap-recovery")
        : m_farcasterRecoveryRequest
          ? QStringLiteral("farcaster-native-recovery")
          : QStringLiteral("recovery");
    m_authenticationErrorText.clear();
    emit authenticationStateChanged();
    // Direct, same-thread delivery to the Qt composition layer. The bridge
    // has no property, field, logging or persistence for custody words.
    if (m_hyperSnapRecoveryRequest)
        emit nativeHyperSnapRecoveryRequested(
            std::move(recoveryWords), m_hyperSnapRecoverySignerConsent);
    else if (m_farcasterRecoveryRequest)
        emit nativeFarcasterRecoveryRequested(
            std::move(recoveryWords), m_farcasterRecoverySignerConsent);
    else
        emit nativeRecoveryRequested(std::move(recoveryWords));
}

void PresentationBridge::cancelSignIn()
{
    emit signInCancelRequested();
}

void PresentationBridge::signOut()
{
    if (!m_isAuthenticated) return;
    // Wait until the session callback confirms signed-out: do not briefly
    // expose Setup behind a still-authenticated account or a failed logout.
    m_signOutRequestedByUser = true;
    emit signOutRequested();
}

void PresentationBridge::setNativeCustodySignerAvailable(bool available)
{
    if (m_nativeCustodySignerAvailable == available) return;
    m_nativeCustodySignerAvailable = available;
    emit stateChanged();
}

void PresentationBridge::refreshSigner()
{
    if (!m_isAuthenticated || m_signerBusy || m_writeReady) { return; }
    emit signerRefreshRequested();
}

void PresentationBridge::provisionSigner()
{
    if (!m_isAuthenticated || m_signerBusy) { return; }
    if (m_accountIdentityIssuer == QStringLiteral("hypersnap:native-registry")) {
        // Serialize explicit native consent with the separate recovery-word
        // flow. No custody key or authorization is inferred from sign-in.
        m_signerPhase = QStringLiteral("provisioning");
        m_signerBusy = true;
        m_writeReady = false;
        m_signerStatusText = qtTrId(
            "genycaster.runtime.waiting_for_custody_approval_and_network_confirmation");
        emit stateChanged();
    }
    m_signerErrorText.clear();
    emit signerProvisionRequested();
}

void PresentationBridge::authorizeNativeHyperSnapSigner(QString recoveryWords)
{
    if (!nativeCustodyAccount() || m_accountFid < (1ULL << 32)) {
        recoveryWords.fill(QChar{});
        return;
    }
    if (beginSignerRecovery(recoveryWords))
        emit nativeHyperSnapSignerAuthorizationRequested(std::move(recoveryWords));
}

void PresentationBridge::authorizeNativeFarcasterSigner(QString recoveryWords)
{
    if (nativeCustodyAccount() || m_accountFid == 0) {
        recoveryWords.fill(QChar{});
        return;
    }
    if (beginSignerRecovery(recoveryWords))
        emit nativeFarcasterSignerAuthorizationRequested(std::move(recoveryWords));
}

bool PresentationBridge::beginSignerRecovery(QString& recoveryWords)
{
    if (!m_runtimeReady || !m_isAuthenticated || m_signerBusy || m_writeReady
        || recoveryWords.size() > 4095
        || !validRecoveryWordCount(recoveryWords,
            !nativeCustodyAccount() && m_accountFid < (1ULL << 32))) {
        recoveryWords.fill(QChar{});
        if (m_isAuthenticated && !m_signerBusy && !m_writeReady) {
            m_signerErrorText = qtTrId("genycaster.setup.recovery_failed_retry");
            emit stateChanged();
        }
        return false;
    }
    // Mark the asynchronous local recovery + registry check in progress
    // immediately, so a second click cannot race the first KEY_ADD.
    m_signerPhase = QStringLiteral("provisioning");
    m_signerBusy = true;
    m_writeReady = false;
    m_signerStatusText = qtTrId(
        "genycaster.runtime.waiting_for_custody_approval_and_network_confirmation");
    m_signerErrorText.clear();
    emit stateChanged();
    return true;
}

void PresentationBridge::revokeSigner()
{
    if (!m_isAuthenticated || m_signerBusy || !m_writeReady) { return; }
    // Block a second Enable interactions click until the registry has
    // confirmed the revoke (or reported failure).
    m_signerPhase = QStringLiteral("checking");
    m_signerBusy = true;
    m_writeReady = false;
    m_signerStatusText = qtTrId("genycaster.shell.revoking");
    m_signerErrorText.clear();
    emit stateChanged();
    emit signerRevokeRequested();
}

int PresentationBridge::utf8ByteCount(const QString& text) const
{
    return static_cast<int>(text.toUtf8().size());
}

void PresentationBridge::publishCast(const QString& text)
{
    publishPreparedCast(text, {}, {}, {});
}

void PresentationBridge::publishPreparedCast(
    const QString& text, const QVariantList& mentionFids, const QVariantList& mentionPositions,
    const QVariantList& embeds, const QString& parentUrl)
{
    if (!m_runtimeReady) {
        m_writeErrorText = qtTrId("genycaster.bridge.the_local_runtime_is_still_starting");
        emit stateChanged();
        return;
    }
    if (!m_isAuthenticated) {
        m_writeErrorText = qtTrId("genycaster.bridge.sign_in_before_publishing_a_cast");
        emit stateChanged();
        return;
    }
    if (!m_writeReady) {
        m_writeErrorText = qtTrId("genycaster.bridge.enable_a_verified_farcaster_signer_before_publishing");
        emit stateChanged();
        return;
    }
    if (m_writeBusy) { return; }
    if (text.trimmed().isEmpty() && embeds.isEmpty()) {
        m_writeErrorText = qtTrId("genycaster.bridge.write_something_before_publishing");
        emit stateChanged();
        return;
    }
    if (text.toUtf8().size() > 1024) {
        m_writeErrorText = qtTrId("genycaster.bridge.farcaster_casts_are_limited_to_1024_utf_8_bytes");
        emit stateChanged();
        return;
    }
    if (mentionFids.size() != mentionPositions.size() || mentionFids.size() > 10) {
        m_writeErrorText = qtTrId("genycaster.bridge.invalid_semantic_mentions");
        emit stateChanged();
        return;
    }
    if (embeds.size() > 2) {
        m_writeErrorText = qtTrId("genycaster.bridge.too_many_cast_embeds");
        emit stateChanged();
        return;
    }
    const QString target = parentUrl.trimmed();
    if (!target.isEmpty() && (target.toUtf8().size() > 256
            || !(target.startsWith(QStringLiteral("https://"))
                 || target.startsWith(QStringLiteral("chain://"))))) {
        m_writeErrorText = QStringLiteral("Invalid channel or token parent URL.");
        emit stateChanged();
        return;
    }
    m_writeBusy = true;
    m_writePhase = QStringLiteral("preparing");
    m_writeStatusText = qtTrId("genycaster.bridge.preparing_a_canonical_farcaster_cast");
    m_writeErrorText.clear();
    emit stateChanged();
    emit publishCastRequested(text, mentionFids, mentionPositions, embeds, target);
}

void PresentationBridge::beginComposer()
{
    if (m_writeBusy) { return; }
    m_writePhase = QStringLiteral("idle");
    m_writeStatusText.clear();
    m_writeErrorText.clear();
    clearReplyTarget();
    emit stateChanged();
}

bool PresentationBridge::prepareReply(const QString& parentCastId)
{
    const QString canonicalParentId = canonicalProtocolCastId(parentCastId);
    if (canonicalParentId.isEmpty()) {
        m_writeErrorText = qtTrId("genycaster.bridge.that_reply_target_has_an_empty_cast_identifier");
        emit stateChanged();
        return false;
    }

    auto capture = [this, &canonicalParentId](const QVariantMap& map) {
        if (canonicalProtocolCastId(map.value(QStringLiteral("castId")).toString()) != canonicalParentId) {
            return false;
        }
        bool ok = false;
        const auto fid = map.value(QStringLiteral("authorFid")).toULongLong(&ok);
        if (!ok || fid == 0) { return false; }
        m_replyParentAuthorFid = fid;
        m_replyParentCastId = canonicalParentId;
        return true;
    };

    if (capture(m_detail)) {
        m_writeErrorText.clear();
        emit stateChanged();
        return true;
    }
    for (const auto& row : m_rows) {
        if (capture(row.toMap())) {
            m_writeErrorText.clear();
            emit stateChanged();
            return true;
        }
    }
    for (const auto& row : m_writeRows) {
        if (capture(row.toMap())) {
            m_writeErrorText.clear();
            emit stateChanged();
            return true;
        }
    }

    m_writeErrorText = qtTrId(
        "genycaster.bridge.reply_target_not_available_as_canonical_cast");
    emit stateChanged();
    return false;
}

bool PresentationBridge::prepareReplyToCast(const QString& parentCastId, double parentAuthorFid)
{
    const QString castId = canonicalProtocolCastId(parentCastId);
    // Provider-supplied target author identity is authoritative even for nested
    // replies not present in the top-level model. Both 40- and 42-char hashes
    // identify the same canonical protocol Cast.
    if (castId.isEmpty() || !std::isfinite(parentAuthorFid) || parentAuthorFid < 1
        || parentAuthorFid > 9007199254740991.0
        || std::floor(parentAuthorFid) != parentAuthorFid) {
        m_writeErrorText = qtTrId("genycaster.bridge.reply_target_not_available_as_canonical_cast");
        emit stateChanged();
        return false;
    }
    m_replyParentAuthorFid = static_cast<qulonglong>(parentAuthorFid);
    m_replyParentCastId = castId;
    m_writeErrorText.clear();
    emit stateChanged();
    return true;
}

void PresentationBridge::clearReplyTarget()
{
    m_replyParentAuthorFid = 0;
    m_replyParentCastId.clear();
}

void PresentationBridge::publishReply(const QString& text)
{
    publishPreparedReply(text, {}, {}, {});
}

void PresentationBridge::publishPreparedReply(
    const QString& text, const QVariantList& mentionFids, const QVariantList& mentionPositions,
    const QVariantList& embeds)
{
    if (!m_runtimeReady) {
        m_writeErrorText = qtTrId("genycaster.bridge.the_local_runtime_is_still_starting");
        emit stateChanged();
        return;
    }
    if (!m_isAuthenticated) {
        m_writeErrorText = qtTrId("genycaster.bridge.sign_in_before_replying_to_a_cast");
        emit stateChanged();
        return;
    }
    if (!m_writeReady) {
        m_writeErrorText = qtTrId("genycaster.bridge.enable_a_verified_farcaster_signer_before_replying");
        emit stateChanged();
        return;
    }
    if (m_writeBusy) { return; }
    if (text.trimmed().isEmpty() && embeds.isEmpty()) {
        m_writeErrorText = qtTrId("genycaster.bridge.write_something_before_replying");
        emit stateChanged();
        return;
    }
    if (text.toUtf8().size() > 1024) {
        m_writeErrorText = qtTrId("genycaster.bridge.farcaster_casts_are_limited_to_1024_utf_8_bytes");
        emit stateChanged();
        return;
    }
    if (mentionFids.size() != mentionPositions.size() || mentionFids.size() > 10) {
        m_writeErrorText = qtTrId("genycaster.bridge.invalid_semantic_mentions");
        emit stateChanged();
        return;
    }
    if (embeds.size() > 2) {
        m_writeErrorText = qtTrId("genycaster.bridge.too_many_cast_embeds");
        emit stateChanged();
        return;
    }
    if (m_replyParentAuthorFid == 0 || m_replyParentCastId.isEmpty()) {
        m_writeErrorText = qtTrId("genycaster.bridge.choose_a_canonical_cast_before_publishing_a_reply");
        emit stateChanged();
        return;
    }

    m_writeBusy = true;
    m_writePhase = QStringLiteral("preparing");
    m_writeStatusText = qtTrId("genycaster.bridge.preparing_a_canonical_farcaster_reply");
    m_writeErrorText.clear();
    emit stateChanged();
    emit publishReplyRequested(text, mentionFids, mentionPositions, embeds, m_replyParentAuthorFid, m_replyParentCastId);
}



void PresentationBridge::publishPreparedThread(const QVariantList& casts)
{
    if (!m_runtimeReady) {
        m_writeErrorText = qtTrId("genycaster.bridge.the_local_runtime_is_still_starting");
        emit stateChanged();
        return;
    }
    if (!m_isAuthenticated) {
        m_writeErrorText = qtTrId("genycaster.bridge.sign_in_before_publishing_a_cast");
        emit stateChanged();
        return;
    }
    if (!m_writeReady) {
        m_writeErrorText = qtTrId("genycaster.bridge.enable_a_verified_farcaster_signer_before_publishing");
        emit stateChanged();
        return;
    }
    if (m_writeBusy) {
        return;
    }
    if (casts.size() < 2 || casts.size() > 24) {
        m_writeErrorText = qtTrId("genycaster.bridge.thread_cast_count_invalid");
        emit stateChanged();
        return;
    }
    for (const auto& value : casts) {
        const QVariantMap cast = value.toMap();
        const QString text = cast.value(QStringLiteral("text")).toString();
        const QVariantList mentionFids = cast.value(QStringLiteral("mentionFids")).toList();
        const QVariantList mentionPositions = cast.value(QStringLiteral("mentionPositions")).toList();
        const QVariantList embeds = cast.value(QStringLiteral("embeds")).toList();
        if (text.trimmed().isEmpty() && embeds.isEmpty()) {
            m_writeErrorText = qtTrId("genycaster.bridge.thread_cast_empty");
            emit stateChanged();
            return;
        }
        if (text.toUtf8().size() > 1024) {
            m_writeErrorText = qtTrId("genycaster.bridge.farcaster_casts_are_limited_to_1024_utf_8_bytes");
            emit stateChanged();
            return;
        }
        if (mentionFids.size() != mentionPositions.size() || mentionFids.size() > 10) {
            m_writeErrorText = qtTrId("genycaster.bridge.invalid_semantic_mentions");
            emit stateChanged();
            return;
        }
        if (embeds.size() > 2) {
            m_writeErrorText = qtTrId("genycaster.bridge.too_many_cast_embeds");
            emit stateChanged();
            return;
        }
    }
    if (!m_replyParentCastId.isEmpty() && m_replyParentAuthorFid == 0) {
        m_writeErrorText = qtTrId("genycaster.bridge.choose_a_canonical_cast_before_publishing_a_reply");
        emit stateChanged();
        return;
    }

    m_writeBusy = true;
    m_writePhase = QStringLiteral("preparing");
    m_writeStatusText = qtTrId("genycaster.bridge.preparing_a_canonical_farcaster_thread");
    m_writeErrorText.clear();
    emit stateChanged();
    emit publishThreadRequested(casts, m_replyParentAuthorFid, m_replyParentCastId);
}

void PresentationBridge::setReaction(
    const QString& kind,
    const qulonglong targetAuthorFid,
    const QString& targetCastId,
    const bool active)
{
    const QString canonicalKind = kind.trimmed().toLower();
    const QString canonicalCastId = canonicalProtocolCastId(targetCastId);
    // A concurrent write or a startup transition is not a missing signer.
    // Do not open another authorization prompt for either state.
    if (m_writeBusy) return;
    if (!m_runtimeReady) {
        m_writeErrorText = qtTrId("genycaster.bridge.the_local_runtime_is_still_starting");
        emit stateChanged();
        return;
    }
    if (!m_isAuthenticated || !m_writeReady) {
        m_writeErrorText = !m_isAuthenticated
            ? qtTrId("genycaster.bridge.sign_in_before_interacting_with_a_cast")
            : qtTrId("genycaster.bridge.enable_a_verified_farcaster_signer_before_interacting");
        emit stateChanged();
        return;
    }
    if ((canonicalKind != QStringLiteral("like") && canonicalKind != QStringLiteral("recast")) ||
        targetAuthorFid == 0U || canonicalCastId.isEmpty()) {
        m_writeErrorText = qtTrId("genycaster.bridge.that_farcaster_reaction_target_is_invalid");
        emit stateChanged();
        return;
    }
    m_writeBusy = true;
    m_writePhase = QStringLiteral("preparing");
    m_writeStatusText = active
        ? qtTrId("genycaster.bridge.preparing_the_farcaster_interaction")
        : qtTrId("genycaster.bridge.preparing_to_remove_the_farcaster_interaction");
    m_writeErrorText.clear();
    emit stateChanged();
    emit reactionRequested(canonicalKind, targetAuthorFid, canonicalCastId, active);
}

void PresentationBridge::setFollowing(const qulonglong targetFid, const bool following)
{
    // A concurrent write or a startup transition is not a missing signer.
    // Do not open another authorization prompt for either state.
    if (m_writeBusy) return;
    if (!m_runtimeReady) {
        m_writeErrorText = qtTrId("genycaster.bridge.the_local_runtime_is_still_starting");
        emit stateChanged();
        return;
    }
    if (!m_isAuthenticated || !m_writeReady) {
        m_writeErrorText = !m_isAuthenticated
            ? qtTrId("genycaster.bridge.sign_in_before_changing_follows")
            : qtTrId("genycaster.bridge.enable_a_verified_farcaster_signer_before_changing_follows");
        emit stateChanged();
        return;
    }
    if (targetFid == 0U || targetFid == m_accountFid) {
        m_writeErrorText = qtTrId("genycaster.bridge.that_farcaster_follow_target_is_invalid");
        emit stateChanged();
        return;
    }
    m_writeBusy = true;
    m_writePhase = QStringLiteral("preparing");
    m_writeStatusText = following
        ? qtTrId("genycaster.bridge.preparing_the_farcaster_follow")
        : qtTrId("genycaster.bridge.preparing_the_farcaster_unfollow");
    m_writeErrorText.clear();
    emit stateChanged();
    emit followingMutationRequested(targetFid, following);
}

void PresentationBridge::setBlocked(const qulonglong targetFid, const bool blocked)
{
    // A concurrent write or a startup transition is not a missing signer.
    // Do not open another authorization prompt for either state.
    if (m_writeBusy) return;
    if (!m_runtimeReady) {
        m_writeErrorText = qtTrId("genycaster.bridge.the_local_runtime_is_still_starting");
        emit stateChanged();
        return;
    }
    if (!m_isAuthenticated || !m_writeReady) {
        m_writeErrorText = !m_isAuthenticated
            ? QStringLiteral("Sign in before blocking a user.")
            : QStringLiteral("A verified signer is required to update a protocol block.");
        emit stateChanged();
        return;
    }
    if (targetFid == 0U || targetFid == m_accountFid) {
        m_writeErrorText = QStringLiteral("Cannot block this account.");
        emit stateChanged();
        return;
    }
    m_writeBusy = true;
    m_writePhase = QStringLiteral("preparing");
    m_writeStatusText = blocked
        ? QStringLiteral("Preparing protocol block.")
        : QStringLiteral("Preparing protocol unblock.");
    m_writeErrorText.clear();
    emit stateChanged();
    emit blockingMutationRequested(targetFid, blocked);
}

void PresentationBridge::removeCast(const qulonglong authorFid, const QString& castId)
{
    const QString canonicalCastId = castId.trimmed();
    // A concurrent write or a startup transition is not a missing signer.
    // Do not open another authorization prompt for either state.
    if (m_writeBusy) return;
    if (!m_runtimeReady) {
        m_writeErrorText = qtTrId("genycaster.bridge.the_local_runtime_is_still_starting");
        emit stateChanged();
        return;
    }
    if (!m_isAuthenticated || !m_writeReady) {
        m_writeErrorText = !m_isAuthenticated
            ? qtTrId("genycaster.bridge.sign_in_before_deleting_a_cast")
            : qtTrId("genycaster.bridge.enable_a_verified_farcaster_signer_before_deleting_a_cast");
        emit stateChanged();
        return;
    }
    if (authorFid == 0U || authorFid != m_accountFid || canonicalCastId.isEmpty()) {
        m_writeErrorText = qtTrId("genycaster.bridge.only_your_own_canonical_farcaster_cast_can_be_deleted");
        emit stateChanged();
        return;
    }
    m_writeBusy = true;
    m_writePhase = QStringLiteral("preparing");
    m_writeStatusText = qtTrId("genycaster.bridge.preparing_the_farcaster_cast_deletion");
    m_writeErrorText.clear();
    emit stateChanged();
    emit removeCastRequested(authorFid, canonicalCastId);
}

void PresentationBridge::openAuthenticationApproval()
{
    const QUrl parsed{m_authenticationApprovalUrl};
    if (!parsed.isValid() ||
        (parsed.scheme() != QStringLiteral("https") && parsed.scheme() != QStringLiteral("http"))) {
        m_authenticationErrorText = qtTrId("genycaster.bridge.the_authentication_approval_link_is_invalid");
        emit authenticationStateChanged();
        emit stateChanged();
        return;
    }
#if defined(Q_OS_WASM)
    const QByteArray approvedUrl = parsed.toString(QUrl::FullyEncoded).toUtf8();
    if (openGenycasterSetupApproval(approvedUrl.constData(),
            genycaster::deployment::openProofIssuer.data()) != 0)
        return;
#endif
    if (!QDesktopServices::openUrl(parsed)) {
        m_authenticationErrorText = qtTrId("genycaster.bridge.the_system_could_not_open_the_farcaster_approval_link");
        emit authenticationStateChanged();
        emit stateChanged();
    }
}

void PresentationBridge::applyRuntimeState(const bool ready, QString errorText)
{
    m_runtimeReady = ready;
    m_isBusy = false;
    m_errorText = errorText;
    m_diagnosticText = ready ? QString{} : std::move(errorText);
    m_statusText = ready ? qtTrId("genycaster.bridge.ready_to_read")
                         : qtTrId("genycaster.bridge.local_runtime_unavailable");
    emit runtimeStateChanged();
    emit stateChanged();
}

void PresentationBridge::applyNetworkReachability(const bool known, const bool online)
{
    const bool changed = m_networkReachabilityKnown != known || m_isOffline != (known && !online);
    m_networkReachabilityKnown = known;
    m_isOffline = known && !online;
    emit stateChanged();
    if (changed) {
        emit networkReachabilityChanged(known, online);
    }
}

void PresentationBridge::applyAuthenticationState(
    const bool available,
    QString phase,
    const qulonglong fid,
    QString username,
    QString displayName,
    QString avatarUrl,
    QString identityIssuer,
    QString approvalUrl,
    QString errorText)
{
    m_authenticationAvailable = available;
    m_authenticationPhase = std::move(phase);
    m_authenticationStateObserved = true;
    const qulonglong previousAccountFid = m_accountFid;
    const QString previousAccountIssuer = m_accountIdentityIssuer;
    // The attempt phase is independent from the already established account
    // session. Starting a replacement/re-authentication flow must not make a
    // verified current account appear signed out until a new proof succeeds.
    m_isAuthenticated = fid > 0;
#if defined(Q_OS_WASM)
    if (m_isAuthenticated || m_authenticationPhase == QStringLiteral("failed")
        || m_authenticationPhase == QStringLiteral("signed-out")) {
        closeGenycasterSetupApproval();
    }
#endif
    if (!m_isAuthenticated && m_signOutRequestedByUser
        && m_authenticationPhase == QStringLiteral("signed-out")) {
        m_showSetupAfterSignOut = true;
        m_signOutRequestedByUser = false;
        if (m_settings != nullptr) {
            m_settings->setValue(QStringLiteral("setup/showAfterSignOut"), true);
            m_settings->sync();
        }
    } else if (m_isAuthenticated || m_authenticationPhase == QStringLiteral("failed")) {
        m_signOutRequestedByUser = false;
    }
    // A returning account must not repeat the first-run wizard after a
    // successful recovery-phrase sign-in. Sign-out deliberately exposes
    // Setup, but that gate is cleared as soon as the previously onboarded
    // account is verified again.
    if (m_isAuthenticated && m_initialSetupCompleted && m_showSetupAfterSignOut) {
        m_showSetupAfterSignOut = false;
        if (m_settings != nullptr) {
            m_settings->remove(QStringLiteral("setup/showAfterSignOut"));
            m_settings->sync();
        }
    }
    m_accountFid = m_isAuthenticated ? fid : 0;
    // The read-only visible-rows projection is account-scoped even when
    // no reaction overlay changed; force rebinding after any viewer switch.
    // A different verified issuer is a new identity even if its numeric FID
    // collides. Ignore transient empty issuer values during reauthorization.
    bool accountRowsChanged = previousAccountFid != m_accountFid
        || (!previousAccountIssuer.isEmpty() && !identityIssuer.isEmpty()
            && previousAccountIssuer != identityIssuer);
    const bool notificationPrincipalChanged = previousAccountFid != m_accountFid
        || previousAccountIssuer != identityIssuer;
    if (notificationPrincipalChanged) {
        ++m_notificationAccountEpoch;
        clearMentionSuggestions();
    }
    if (accountRowsChanged) {
        // No delayed hydration may reintroduce viewer fields from the former
        // principal after the existing cache has been scrubbed.
        m_pendingReferencePreviews.clear();
        if (m_profileIsOwnAccount)
            emit ownProfileReadAffinityRequested(false, nativeCustodyAccount());
        m_profileIsOwnAccount = false;
        m_ownProfileReadReady = false;
        m_socialReturnOwnProfile = false;
        m_topicPreviewCasts.clear();
        emit topicPreviewCastsChanged();
        m_bookmarkedCasts = (m_accountFid != 0 && m_settings)
            ? normalizedAccountBookmarks(m_settings->value(
                QStringLiteral("bookmarks/account_%1").arg(m_accountFid)).toList())
            : QVariantList{};
        emit bookmarksChanged();
        // Cached public content survives an account switch, but its viewer
        // overlays do not. The previous snapshot and per-cast known-state map
        // must both be invalidated before the next account hydrates them.
        accountRowsChanged = clearViewerFields(m_rows) || accountRowsChanged;
        clearViewerFields(m_pendingFeedRows);
        clearViewerFields(m_explorerArtRows);
        clearViewerFields(m_detail);
        for (auto it = m_profileListCache.begin(); it != m_profileListCache.end(); ++it) {
            clearViewerFields(it.value());
        }
        for (auto it = m_profileDetailCache.begin(); it != m_profileDetailCache.end(); ++it) {
            clearViewerFields(it.value());
        }
        for (auto it = m_referencedPreviewCache.begin(); it != m_referencedPreviewCache.end(); ++it) {
            clearViewerFields(it.value());
        }
        if (clearViewerFields(m_searchResults)) emit searchChanged();
        m_viewerReactionKnownStates.clear();
    }
    m_accountIdentityIssuer = m_isAuthenticated ? std::move(identityIssuer) : QString{};
    m_accountUsername = m_isAuthenticated && !nativeCustodyAccount()
        ? visibleProfileUsername(std::move(username)) : QString{};
    m_accountName = m_isAuthenticated
        ? (displayName.isEmpty() ? m_accountUsername : std::move(displayName))
        : QString{};
    m_accountAvatarUrl = m_isAuthenticated ? std::move(avatarUrl) : QString{};
    m_authenticationApprovalUrl = std::move(approvalUrl);
    m_authenticationErrorText = std::move(errorText);
    if (!m_isAuthenticated || accountRowsChanged) {
        if (!m_writeRows.isEmpty() && !m_rows.isEmpty()) {
            QVariantList retained{};
            retained.reserve(m_rows.size());
            for (const auto& row : m_rows) {
                const QString castId = row.toMap().value(QStringLiteral("castId")).toString();
                bool wasOptimistic = false;
                for (const auto& writeRow : m_writeRows) {
                    if (!castId.isEmpty() &&
                        writeRow.toMap().value(QStringLiteral("castId")).toString() == castId) {
                        wasOptimistic = true;
                        break;
                    }
                }
                if (!wasOptimistic) { retained.push_back(row); }
            }
            m_rows = std::move(retained);
            accountRowsChanged = true;
        }
        m_writeRows.clear();
        m_viewerReactionSnapshot.clear();
        m_reactionOverrides.clear();
        m_followOverrides.clear();
        m_followsMeSnapshot.clear();
        m_blockOverrides.clear();
        m_blockByMeSnapshot.clear();
        m_blocksMeSnapshot.clear();
        const auto eraseBlockFields = [](QVariantMap& value) {
            value.remove(QStringLiteral("blockedByMe"));
            value.remove(QStringLiteral("blockedByMeKnown"));
            value.remove(QStringLiteral("blocksMe"));
            value.remove(QStringLiteral("blocksMeKnown"));
        };
        eraseBlockFields(m_detail);
        for (auto it = m_profileDetailCache.begin(); it != m_profileDetailCache.end(); ++it)
            eraseBlockFields(it.value());
        clearSearchSuggestions();
        m_lastPublishedCastId.clear();
        m_accountProfile.clear();
        clearReplyTarget();
    }
    if (!m_isAuthenticated || accountRowsChanged || notificationPrincipalChanged) {
        m_notificationRows.clear();
        m_notificationNext.clear();
        m_notificationsErrorText.clear();
        m_notificationsBusy = false;
        m_notificationSeenAtMs = 0;
        m_notificationUnreadCount = 0;
        m_notificationBadgeBusy = false;
        emit notificationsChanged();
        emit desktopNotificationPreferenceChanged();
    }
    // Onboarding is a one-time local UX preference, not an authentication
    // credential. Losing a volatile browser session must never erase Setup.
    // Sign-out still clears all write authority below.
    // Authentication proves account ownership only. Sign-out clears write authority
    // immediately; an authenticated session keeps the separately observed signer state.
    if (!m_isAuthenticated) {
        m_writeReady = false;
        m_signerPhase = QStringLiteral("signed-out");
        m_signerBusy = false;
        m_signerStatusText = qtTrId("genycaster.bridge.sign_in_before_enabling_interactions");
        m_signerErrorText.clear();
        m_writeBusy = false;
        m_writePhase = QStringLiteral("idle");
        m_writeStatusText.clear();
        m_writeErrorText.clear();
    } else if (accountRowsChanged) {
        // A signer belongs to an account, never to the previous UI session.
        m_writeReady = false;
        m_signerPhase = QStringLiteral("checking");
        m_signerBusy = true;
        m_signerStatusText.clear();
        m_signerErrorText.clear();
    } else {
        m_writeReady = m_signerPhase == QStringLiteral("ready");
    }
    // A newly established principal starts at Home, never a stale profile
    // or detail stack owned by the preceding viewer.
    if (accountRowsChanged) {
        clearDetailHistory();
        m_detail.clear();
        m_profileFid = 0;
        m_currentCastId.clear();
        // FID-only caches are not valid across a changed protocol principal.
        m_profileDetailCache.clear();
        m_profileListCache.clear();
        m_activeView = QStringLiteral("feed");
        m_feedStarted = false;
        m_pendingFeedRows.clear();
        m_rows.clear();
        m_next.clear();
    }
    emit authenticationStateChanged();
    emit setupStateChanged();
    if (accountRowsChanged) publishRowsChanged();
    emit stateChanged();
    if (accountRowsChanged && m_runtimeReady)
        selectFeed(m_isAuthenticated ? QStringLiteral("following") : QStringLiteral("trending"));
}

void PresentationBridge::applyAccountProfile(
    const qulonglong fid, QString displayName, QString username, QString avatarUrl, QVariantMap profile)
{
    if (!m_isAuthenticated || fid == 0 || fid != m_accountFid || profile.isEmpty()) {
        return;
    }
    // Ignore delayed background hydration once a protocol-pinned own-profile
    // read has supplied authoritative social counts. Never update even the
    // account label/avatar from a competing read route in this case.
    if (m_profileIsOwnAccount && m_ownProfileReadReady && fid == m_profileFid)
        return;
    m_accountUsername = nativeCustodyAccount()
        ? QString{} : visibleProfileUsername(std::move(username));
    m_accountName = displayName.isEmpty() ? m_accountUsername : std::move(displayName);
    m_accountAvatarUrl = std::move(avatarUrl);
    m_accountProfile = std::move(profile);
    m_profileDetailCache.insert(fid, m_accountProfile);
    // A provider may hydrate the author metadata after locally signed casts
    // were shown, or an indexer may initially return "Unknown" for this FID.
    // Reconcile the verified account profile into existing cast projections
    // instead of retaining stale placeholder identity labels indefinitely.
    bool rowsChanged = false;
    const auto hydrateOwnRows = [this, fid, &rowsChanged](QVariantList& rows) {
        for (auto& value : rows) {
            auto cast = value.toMap();
            if (cast.value(QStringLiteral("authorFid")).toULongLong() != fid)
                continue;
            bool changed = false;
            if (!m_accountName.isEmpty()
                && cast.value(QStringLiteral("displayName")).toString() != m_accountName) {
                cast.insert(QStringLiteral("displayName"), m_accountName);
                changed = true;
            }
            if (cast.value(QStringLiteral("author")).toString() != m_accountUsername) {
                cast.insert(QStringLiteral("author"), m_accountUsername);
                changed = true;
            }
            if (cast.value(QStringLiteral("username")).toString() != m_accountUsername) {
                cast.insert(QStringLiteral("username"), m_accountUsername);
                changed = true;
            }
            if (!m_accountAvatarUrl.isEmpty()
                && cast.value(QStringLiteral("avatarUrl")).toString() != m_accountAvatarUrl) {
                cast.insert(QStringLiteral("avatarUrl"), m_accountAvatarUrl);
                changed = true;
            }
            if (changed) {
                value = std::move(cast);
                rowsChanged = true;
            }
        }
    };
    hydrateOwnRows(m_rows);
    hydrateOwnRows(m_writeRows);
    hydrateOwnRows(m_pendingFeedRows);
    for (auto it = m_profileListCache.begin(); it != m_profileListCache.end(); ++it)
        hydrateOwnRows(it.value());
    if (rowsChanged) emit this->rowsChanged();
    emit authenticationStateChanged();
    emit stateChanged();
}

void PresentationBridge::applyAuthenticationError(QString errorText)
{
    // A failed recovery is terminal. Merely updating its error label leaves
    // authenticationPhase == "starting", which permanently disables all
    // 24 recovery inputs until the app is restarted.
    if (!m_isAuthenticated
        && (m_authenticationRoute == QStringLiteral("hypersnap-recovery")
            || m_authenticationRoute == QStringLiteral("farcaster-native-recovery")
            || m_authenticationRoute == QStringLiteral("recovery"))) {
        m_authenticationPhase = QStringLiteral("failed");
    }
    m_authenticationErrorText = std::move(errorText);
    emit authenticationStateChanged();
    emit stateChanged();
}

void PresentationBridge::applySignerState(
    QString phase,
    const bool busy,
    const bool writeReady,
    QString statusText,
    QString errorText)
{
    m_signerPhase = std::move(phase);
    m_signerBusy = busy;
    m_writeReady = m_isAuthenticated && writeReady;
    m_signerStatusText = std::move(statusText);
    m_signerErrorText = std::move(errorText);

    // Revoking a signer changes privileges, not onboarding completion.
    emit stateChanged();
}

void PresentationBridge::applyVerifiedBrowserWrite(QString hash, const bool publishedCast)
{
    // The browser signing adapter must have validated the returned exact
    // BLAKE3-20 hash against Snapchain's submit response. Never fake a feed
    // entry from an unindexed Cast, including after a successful submit.
    if (!m_isAuthenticated || !m_writeReady || hash.size() != 42
        || !hash.startsWith(QStringLiteral("0x"))) return;
    for (const QChar character : QStringView{hash}.mid(2)) {
        const ushort value = character.unicode();
        if (!((value >= '0' && value <= '9') ||
              (value >= 'a' && value <= 'f') ||
              (value >= 'A' && value <= 'F'))) return;
    }
    if (publishedCast) m_lastPublishedCastId = hash.toLower();
    applyWriteState(QStringLiteral("confirmed"), false, {}, {});
}

void PresentationBridge::applyWriteState(
    QString phase,
    const bool busy,
    QString statusText,
    QString errorText,
    QVariantMap presentationMutation)
{
    m_writePhase = std::move(phase);
    m_writeBusy = busy;
    m_writeStatusText = std::move(statusText);
    m_writeErrorText = std::move(errorText);

    const QString operationKind = presentationMutation.value(QStringLiteral("operationKind")).toString();
    // Write-status-only updates must never notify the entire feed binding.
    bool writeRowsChanged = false;
    const QString castId = presentationMutation.value(QStringLiteral("castId")).toString();
    if (operationKind == QStringLiteral("publish-cast") && !castId.isEmpty()) {
        // A rejected local write is not a Farcaster cast. Remove its
        // optimistic row immediately; retain the durable outbox record for
        // diagnosis instead of displaying failed drafts in the public feed.
        if (m_writePhase == QStringLiteral("failed")
            || m_writePhase == QStringLiteral("blocked")) {
            removeCastPresentation(m_writeRows, castId);
            removeCastPresentation(m_rows, castId);
            publishRowsChanged();
            emit stateChanged();
            return;
        }
        if (m_writePhase == QStringLiteral("confirmed")) {
            m_lastPublishedCastId = castId;
        }
        bool replaced = false;
        for (qsizetype index = 0; index < m_writeRows.size(); ++index) {
            if (canonicalCastKey(m_writeRows[index].toMap().value(QStringLiteral("castId")).toString()) == canonicalCastKey(castId)) {
                m_writeRows[index] = presentationMutation;
                replaced = true;
                break;
            }
        }
        if (!replaced) { m_writeRows.prepend(presentationMutation); }

        // Discovery timelines follow provider ordering. Never pin locally
        // published casts above For You; optimistic writes belong to the
        // author's profile until the feed provider actually returns them.
        if ((m_activeView == QStringLiteral("profile") &&
             (m_profileFeed == QStringLiteral("user-posts") ||
              m_profileFeed == QStringLiteral("user-quotes") ||
              m_profileFeed == QStringLiteral("user-replies")) &&
             m_profileFid == m_accountFid)) {
            QVariantList merged{};
            merged.reserve(m_writeRows.size() + m_rows.size());
            for (const auto& row : m_writeRows) {
                if (m_activeView != QStringLiteral("profile") ||
                    writeRowEligibleForProfileFeed(row.toMap(), m_profileFeed)) {
                    merged.push_back(row);
                }
            }
            for (const auto& row : m_rows) {
                const QString existingId = row.toMap().value(QStringLiteral("castId")).toString();
                bool duplicate = false;
                for (const auto& writeRow : m_writeRows) {
                    if (!existingId.isEmpty() &&
                        canonicalCastKey(writeRow.toMap().value(QStringLiteral("castId")).toString()) == canonicalCastKey(existingId)) {
                        duplicate = true;
                        break;
                    }
                }
                if (!duplicate) { merged.push_back(row); }
            }
            m_rows = std::move(merged);
            deduplicateCastRows(m_rows);
            writeRowsChanged = true;
        }
    }

    const QString targetCastId = presentationMutation.value(QStringLiteral("targetCastId")).toString();
    if ((operationKind == QStringLiteral("like") || operationKind == QStringLiteral("unlike") ||
         operationKind == QStringLiteral("recast") || operationKind == QStringLiteral("undo-recast")) &&
        !targetCastId.isEmpty() && m_writePhase == QStringLiteral("confirmed")) {
        const bool active = operationKind == QStringLiteral("like") || operationKind == QStringLiteral("recast");
        const QString reaction = (operationKind == QStringLiteral("like") || operationKind == QStringLiteral("unlike"))
            ? QStringLiteral("like") : QStringLiteral("recast");
        rememberReactionOverride(m_reactionOverrides, targetCastId, reaction, active);
        updateReactionPresentation(m_rows, targetCastId, reaction, active);
        updateReactionPresentation(m_pendingFeedRows, targetCastId, reaction, active);
        writeRowsChanged = !m_rows.isEmpty();
        updateReactionPresentation(m_writeRows, targetCastId, reaction, active);
        updateReactionPresentation(m_detail, targetCastId, reaction, active);
    } else if (operationKind == QStringLiteral("follow") || operationKind == QStringLiteral("unfollow")) {
        const qulonglong targetFid = presentationMutation.value(QStringLiteral("targetFid")).toULongLong();
        const bool isFollowing = operationKind == QStringLiteral("follow");
        rememberFollowingOverride(m_followOverrides, targetFid, isFollowing);
        applyFollowingOverrides(m_rows, m_followOverrides);
        writeRowsChanged = !m_rows.isEmpty();
        applyFollowingOverride(m_detail, m_followOverrides);
    } else if ((operationKind == QStringLiteral("block")
                || operationKind == QStringLiteral("unblock"))
               && m_writePhase == QStringLiteral("confirmed")) {
        const qulonglong targetFid =
            presentationMutation.value(QStringLiteral("targetFid")).toULongLong();
        if (targetFid != 0 && targetFid != m_accountFid) {
            const QString key = QString::number(targetFid);
            const bool blocked = operationKind == QStringLiteral("block");
            m_blockOverrides.insert(key, blocked);
            m_blockByMeSnapshot.insert(key, blocked);
            if (m_activeView == QStringLiteral("profile")
                && m_detail.value(QStringLiteral("fid")).toULongLong() == targetFid) {
                m_detail.insert(QStringLiteral("blockedByMe"), blocked);
                m_detail.insert(QStringLiteral("blockedByMeKnown"), true);
                m_profileDetailCache.insert(targetFid, m_detail);
            }
        }
    } else if (operationKind == QStringLiteral("remove-cast") && !targetCastId.isEmpty()
               && m_writePhase == QStringLiteral("confirmed")) {
        m_lastRemovedCastId = targetCastId;
        writeRowsChanged = !m_rows.isEmpty();
        removeCastPresentation(m_rows, targetCastId);
        removeCastPresentation(m_writeRows, targetCastId);
        removeReplyPresentation(m_detail, targetCastId);
        if (m_activeView == QStringLiteral("cast") &&
            canonicalCastKey(m_detail.value(QStringLiteral("castId")).toString())
                == canonicalCastKey(targetCastId)) {
            m_activeView = QStringLiteral("feed");
            m_detail.clear();
        }
    }

    if (operationKind == QStringLiteral("publish-cast") &&
        m_writePhase == QStringLiteral("queued")) {
        emit castQueued();
    }
    if (writeRowsChanged) publishRowsChanged();
    emit stateChanged();
}

void PresentationBridge::applyCastProjections(const qulonglong accountFid, QVariantList casts)
{
    if (!m_isAuthenticated || m_accountFid != accountFid) return;
    // A network or signer restoration may already have emitted a fresher
    // state for the same signed cast. Never replace that with older SQLite
    // snapshot state from an asynchronous startup read.
    for (const auto& value : casts) {
        const auto row = value.toMap();
        const QString id = row.value(QStringLiteral("castId")).toString();
        if (id.isEmpty() || row.value(QStringLiteral("operationKind")).toString()
                != QStringLiteral("publish-cast")) continue;
        bool found = false;
        for (const auto& existing : m_writeRows) {
            if (canonicalCastKey(existing.toMap().value(QStringLiteral("castId")).toString()) == canonicalCastKey(id)) {
                found = true;
                break;
            }
        }
        if (!found) m_writeRows.push_back(row);
    }
    const bool eligibleView = m_activeView == QStringLiteral("feed") ||
        (m_activeView == QStringLiteral("profile") && m_profileFid == m_accountFid);
    if (eligibleView) {
        QVariantList merged{};
        for (const auto& value : m_writeRows) {
            const auto row = value.toMap();
            if (m_activeView == QStringLiteral("profile") &&
                !writeRowEligibleForProfileFeed(row, m_profileFeed)) continue;
            bool alreadyOnNetwork = false;
            for (const auto& networkRow : m_rows) {
                if (canonicalCastKey(networkRow.toMap().value(QStringLiteral("castId")).toString())
                    == canonicalCastKey(row.value(QStringLiteral("castId")).toString())) {
                    alreadyOnNetwork = true;
                    break;
                }
            }
            if (!alreadyOnNetwork) merged.push_back(value);
        }
        for (const auto& value : m_rows) merged.push_back(value);
        m_rows = std::move(merged);
        deduplicateCastRows(m_rows);
        publishRowsChanged();
    }
    emit stateChanged();
}

void PresentationBridge::applyReactionProjections(QVariantList reactions)
{
    m_reactionOverrides.clear();
    for (const auto& value : reactions) {
        const QVariantMap projection = value.toMap();
        rememberReactionOverride(
            m_reactionOverrides,
            projection.value(QStringLiteral("castId")).toString(),
            projection.value(QStringLiteral("kind")).toString(),
            projection.value(QStringLiteral("active")).toBool());
    }
    applyReactionOverrides(m_rows, m_reactionOverrides);
    applyReactionOverrides(m_pendingFeedRows, m_reactionOverrides);
    applyReactionOverrides(m_writeRows, m_reactionOverrides);
    applyReactionOverrides(m_detail, m_reactionOverrides);
    if (!m_rows.isEmpty()) publishRowsChanged();
    emit stateChanged();
}

void PresentationBridge::applyViewerReactionSnapshot(QVariantList reactions)
{
    m_viewerReactionSnapshot.clear();
    m_viewerReactionKnownStates.clear();
    for (const auto& value : reactions) {
        const QVariantMap snapshot = value.toMap();
        const QString castId = snapshot.value(QStringLiteral("castId")).toString();
        if (snapshot.value(QStringLiteral("liked")).toBool()) {
            rememberReactionOverride(m_viewerReactionSnapshot, castId, QStringLiteral("like"), true);
        }
        if (snapshot.value(QStringLiteral("recasted")).toBool()) {
            rememberReactionOverride(m_viewerReactionSnapshot, castId, QStringLiteral("recast"), true);
        }
    }
    applyViewerReactionSnapshotTo(m_rows, m_viewerReactionSnapshot);
    applyViewerReactionSnapshotTo(m_pendingFeedRows, m_viewerReactionSnapshot);
    applyViewerReactionSnapshotTo(m_writeRows, m_viewerReactionSnapshot);
    applyViewerReactionSnapshotTo(m_detail, m_viewerReactionSnapshot);
    applyReactionOverrides(m_rows, m_reactionOverrides);
    applyReactionOverrides(m_pendingFeedRows, m_reactionOverrides);
    applyReactionOverrides(m_writeRows, m_reactionOverrides);
    applyReactionOverrides(m_detail, m_reactionOverrides);
    if (!m_rows.isEmpty()) publishRowsChanged();
    emit stateChanged();
}

void PresentationBridge::applyViewerReactionDelta(QVariantList reactions)
{
    QHash<QString, quint8> deltas{};
    for (const auto& value : reactions) {
        const QVariantMap reaction = value.toMap();
        const QString castId = reaction.value(QStringLiteral("castId")).toString();
        const QString canonical = canonicalCastKey(castId);
        if (canonical.isEmpty()) {
            continue;
        }

        const bool knowsLike = reaction.contains(QStringLiteral("liked"));
        const bool knowsRecast = reaction.contains(QStringLiteral("recasted"));
        if (!knowsLike && !knowsRecast) {
            continue;
        }
        const bool liked = reaction.value(QStringLiteral("liked")).toBool();
        const bool recasted = reaction.value(QStringLiteral("recasted")).toBool();
        const QString likeKey = reactionOverrideKey(canonical, QStringLiteral("like"));
        const QString recastKey = reactionOverrideKey(canonical, QStringLiteral("recast"));
        const auto previous = m_viewerReactionKnownStates.constFind(canonical);
        quint8 knownState = previous == m_viewerReactionKnownStates.cend()
            ? quint8{0} : previous.value();
        if (knowsLike) {
            knownState = static_cast<quint8>((knownState & ~1U) | 4U | (liked ? 1U : 0U));
        }
        if (knowsRecast) {
            knownState = static_cast<quint8>((knownState & ~2U) | 8U | (recasted ? 2U : 0U));
        }
        if (previous != m_viewerReactionKnownStates.cend()
            && previous.value() == knownState) {
            continue; // Identical complete evidence, no broad QML update.
        }
        m_viewerReactionKnownStates.insert(canonical, knownState);
        deltas.insert(canonical, knownState);
        if (knowsLike) {
            m_viewerReactionSnapshot.remove(likeKey);
            if (liked) {
                rememberReactionOverride(m_viewerReactionSnapshot, canonical, QStringLiteral("like"), true);
            }
        }
        if (knowsRecast) {
            m_viewerReactionSnapshot.remove(recastKey);
            if (recasted) {
                rememberReactionOverride(m_viewerReactionSnapshot, canonical, QStringLiteral("recast"), true);
            }
        }

    }
    if (deltas.isEmpty()) {
        return;
    }
    // One pass over each retained surface, not one per received cast.
    // Each modified row applies optimistic overrides locally.
    const bool changedRows = applyViewerReactionDeltasTo(m_rows, deltas, m_reactionOverrides);
    bool visibleChanged = changedRows;
    visibleChanged |= applyViewerReactionDeltasTo(
        m_pendingFeedRows, deltas, m_reactionOverrides);
    visibleChanged |= applyViewerReactionDeltasTo(
        m_writeRows, deltas, m_reactionOverrides);
    visibleChanged |= applyViewerReactionDeltasTo(
        m_detail, deltas, m_reactionOverrides);
    if (visibleChanged) {
        if (changedRows) publishRowsChanged();
        emit stateChanged();
    }
}

void PresentationBridge::applyFollowingProjections(QVariantList following)
{
    m_followOverrides.clear();
    for (const auto& value : following) {
        const QVariantMap projection = value.toMap();
        rememberFollowingOverride(
            m_followOverrides,
            projection.value(QStringLiteral("targetFid")).toULongLong(),
            projection.value(QStringLiteral("following")).toBool());
    }
    applyFollowingOverrides(m_rows, m_followOverrides);
    applyFollowingOverrides(m_pendingFeedRows, m_followOverrides);
    applyFollowingOverride(m_detail, m_followOverrides);
    applyFollowingOverrides(m_searchResults, m_followOverrides);
    emit searchChanged();
    if (!m_rows.isEmpty()) publishRowsChanged();
    emit stateChanged();
}

void PresentationBridge::applySearchSuggestions(
    QString query, QVariantList results, QString errorText, const bool busy)
{
    if (query.trimmed() != m_searchQuery) {
        return;
    }
    m_searchResults = std::move(results);
    applyFollowingOverrides(m_searchResults, m_followOverrides);
    for (auto& value : m_searchResults) {
        QVariantMap item = value.toMap();
        applyFollowsMeSnapshot(item, m_followsMeSnapshot);
        value = std::move(item);
    }
    m_searchErrorText = std::move(errorText);
    m_searchBusy = busy;
    emit searchChanged();
}

void PresentationBridge::applyLookupState(QString status, QString error, QString diagnostic,
    const bool busy, const bool stale, const bool sourceUnavailable)
{
    m_statusText = std::move(status);
    if (!busy) {
        m_errorText = std::move(error);
        m_diagnosticText = std::move(diagnostic);
        m_sourceUnavailable = sourceUnavailable;
    }
    m_isBusy = busy;
    m_isStale = stale;
    emit stateChanged();
}

void PresentationBridge::applyIdentity(const qulonglong fid, QString displayName,
    QString username, QVariantMap profile, QString status, QString error, QString diagnostic, const bool busy,
    const bool stale, const bool sourceUnavailable)
{
    m_identityFid = fid;
    m_identityName = displayName.isEmpty()
        ? visibleProfileUsername(std::move(username)) : std::move(displayName);
    m_statusText = std::move(status);
    if (!busy) {
        m_errorText = std::move(error);
        m_diagnosticText = std::move(diagnostic);
        m_sourceUnavailable = sourceUnavailable;
    }
    m_isBusy = busy;
    m_isStale = stale;
    const bool updatesAccountProfile = fid != 0 && fid == m_accountFid && !profile.isEmpty();
    if (updatesAccountProfile) {
        m_accountProfile = std::move(profile);
        m_profileDetailCache.insert(fid, m_accountProfile);
        m_accountUsername = nativeCustodyAccount() ? QString{}
            : visibleProfileUsername(
                m_accountProfile.value(QStringLiteral("username")).toString());
        const QString accountDisplayName =
            m_accountProfile.value(QStringLiteral("displayName")).toString();
        m_accountName = accountDisplayName.isEmpty() ? m_accountUsername : accountDisplayName;
        m_accountAvatarUrl = m_accountProfile.value(QStringLiteral("avatarUrl")).toString();
        emit authenticationStateChanged();
    }
    emit stateChanged();

    if (m_shouldOpenFollowingAfterIdentity && m_identityFid != 0 && !m_isBusy) {
        m_shouldOpenFollowingAfterIdentity = false;
        emit identityOpened();
        QMetaObject::invokeMethod(this,
            [this] { selectFeed(QStringLiteral("following")); },
            Qt::QueuedConnection);
    }
}

void PresentationBridge::applyNotifications(
    QVariantList rows, QString next, QString errorText, const bool busy, const bool append)
{
    if (append) {
        QHash<QString, bool> seen{};
        for (const QVariant& value : std::as_const(m_notificationRows)) {
            seen.insert(value.toMap().value(QStringLiteral("id")).toString(), true);
        }
        for (QVariant& value : rows) {
            const QString id = value.toMap().value(QStringLiteral("id")).toString();
            if (id.isEmpty() || seen.contains(id)) {
                continue;
            }
            seen.insert(id, true);
            m_notificationRows.push_back(std::move(value));
        }
    } else if (!busy || m_notificationRows.isEmpty()) {
        m_notificationRows = std::move(rows);
    }
    if (!busy) {
        m_notificationNext = std::move(next);
    }
    m_notificationsErrorText = std::move(errorText);
    m_notificationsBusy = busy;
    emit notificationsChanged();
}

void PresentationBridge::applyNotificationBadge(
    QVariantList observedAtMs, const bool busy, const bool authoritative)
{
    m_notificationBadgeBusy = busy;
    if (!m_isAuthenticated || m_accountFid == 0) {
        if (m_notificationUnreadCount != 0) {
            m_notificationUnreadCount = 0;
            emit notificationsChanged();
        }
        return;
    }
    if (!authoritative) {
        return;
    }

    int unread = 0;
    qlonglong newestUnread = 0;
    for (const QVariant& value : std::as_const(observedAtMs)) {
        if (value.toLongLong() > m_notificationSeenAtMs) {
            newestUnread = std::max(newestUnread, value.toLongLong());
            ++unread;
        }
    }
    if (unread != m_notificationUnreadCount) {
        m_notificationUnreadCount = unread;
        emit notificationsChanged();
    }
    emit notificationActivityObserved(newestUnread);
}

void PresentationBridge::restoreNotificationSeenAt(
    const qulonglong accountFid, const qlonglong observedAtMs)
{
    if (!m_isAuthenticated || m_accountFid == 0 || accountFid != m_accountFid) {
        return;
    }
    if (observedAtMs <= m_notificationSeenAtMs) return;
    m_notificationSeenAtMs = std::max<qlonglong>(0, observedAtMs);
    m_notificationUnreadCount = 0;
    emit notificationsChanged();
}

void PresentationBridge::applyList(QString view, QString selector, QVariantList rows,
    QString next, QString status, QString error, QString diagnostic, const bool busy,
    const bool stale, const bool sourceUnavailable, const bool paginationRequest,
    const bool boundedLocalSnapshot)
{
    // Read callbacks must not navigate. A profile timeline can complete after
    // Back has returned to its parent Cast/Notifications and otherwise reopen
    // the departed profile even if applyDetail() rejects its metadata.
    if (view == QStringLiteral("profile")
        && (m_activeView != QStringLiteral("profile") || selector != m_profileFeed))
        return;
    // Likewise, a late feed page must not replace an open Cast or profile.
    // selectFeed() establishes the new view before requesting its first page.
    if (view == QStringLiteral("feed")
        && (m_activeView == QStringLiteral("cast")
            || m_activeView == QStringLiteral("profile")))
        return;
    const QString currentSelector = m_activeView == QStringLiteral("feed") ? m_activeFeed
        : m_activeView == QStringLiteral("profile") ? m_profileFeed : m_activeView;
    const bool sameSurface = view == m_activeView && selector == currentSelector;

    // Loading another page must not republish the already-visible cache snapshot.
    // Doing so discards asynchronously hydrated reply/quote context and changes
    // delegate heights above the viewport before the network page arrives. Keep
    // the current presentation immutable until the terminal pagination snapshot.
    if (sameSurface && !busy && !paginationRequest && !error.isEmpty()
        && !m_rows.isEmpty() && !m_feedSourceSwitchPending
        && (view == QStringLiteral("feed") || view == QStringLiteral("profile"))) {
        // A failed refresh is not an authoritative replacement. A bounded
        // cache snapshot must never truncate already-present hydrated rows
        // or move a user's reading position when the provider is offline.
        m_statusText = std::move(status);
        m_errorText = std::move(error);
        m_diagnosticText = std::move(diagnostic);
        m_sourceUnavailable = sourceUnavailable;
        m_isBusy = false;
        m_isStale = stale;
        emit stateChanged();
        return;
    }
    if (sameSurface && busy && !m_rows.isEmpty() && !m_feedSourceSwitchPending) {
        // Cached snapshots published at the start of ANY in-place refresh
        // are not fresh content. Keep the already-rendered timeline intact
        // until the provider result arrives instead of replacing its rich
        // delegates with cached copies mid-scroll (including first pages).
        m_statusText = std::move(status);
        m_isBusy = true;
        m_isStale = stale;
        emit stateChanged();
        return;
    }

    QList<qsizetype> touchedPaginationRows{};
    const bool incrementalFeedPage = paginationRequest && sameSurface
        && view == QStringLiteral("feed") && !m_rows.isEmpty()
        && m_writeRows.isEmpty() && !m_feedSourceSwitchPending;
    if (paginationRequest && sameSurface && !m_rows.isEmpty()) {
        touchedPaginationRows = reconcilePaginationPresentation(m_rows, rows);
    }

    // A bounded warm cache refresh is authoritative only for its leading
    // window. Reconciling that prefix by stable identity keeps already-loaded
    // older windows and the current scroll anchor reachable (also offline).
    // Entries absent from a partial prefix cannot be declared deleted.
    const bool preserveWarmTail = boundedLocalSnapshot && sameSurface
        && !busy && !paginationRequest && error.isEmpty()
        && !m_feedSourceSwitchPending && !m_bufferNextFeedRefresh
        && (view == QStringLiteral("feed") || view == QStringLiteral("profile"))
        && m_rows.size() >= rows.size();
    if (preserveWarmTail) {
        m_pendingFeedRows = reconcileRefreshPresentation(m_rows, rows, m_pendingFeedRows);
        rows = m_rows;
    }

    const bool bufferedFeedRefresh = !paginationRequest && sameSurface
        && view == QStringLiteral("feed") && m_bufferNextFeedRefresh && !m_rows.isEmpty();
    if (bufferedFeedRefresh) {
        m_pendingFeedRows = reconcileRefreshPresentation(m_rows, rows, m_pendingFeedRows);
        rows = m_rows;
        m_bufferNextFeedRefresh = false;
    }

    m_activeView = std::move(view);
    if (m_activeView == QStringLiteral("feed")) {
        m_feedSourceSwitchPending = false;
        m_feedStarted = true;
        m_activeFeed = std::move(selector);
    } else if (m_activeView == QStringLiteral("profile")) {
        m_profileFeed = std::move(selector);
        // Keep semantic profile tabs authoritative even when an older cached
        // snapshot was produced before provider-side Posts/Quotes/Replies
        // filtering was introduced. This also prevents stale reply rows from
        // resurfacing while the network refresh is unavailable.
        enforceProfileFeedSemantics(rows, m_profileFeed);
    }
    // Keep local write overlays out of provider-ranked discovery feeds.
    const bool mergeLocalWrites = !m_writeRows.isEmpty() &&
        ((m_activeView == QStringLiteral("profile") &&
          (m_profileFeed == QStringLiteral("user-posts") ||
           m_profileFeed == QStringLiteral("user-quotes") ||
           m_profileFeed == QStringLiteral("user-replies")) &&
          m_profileFid == m_accountFid));
    if (mergeLocalWrites) {
        QVariantList retainedWriteRows{};
        QVariantList merged{};
        retainedWriteRows.reserve(m_writeRows.size());
        merged.reserve(m_writeRows.size() + rows.size());
        for (const auto& writeRow : m_writeRows) {
            const auto map = writeRow.toMap();
            const bool eligible = m_activeView != QStringLiteral("profile") ||
                writeRowEligibleForProfileFeed(map, m_profileFeed);
            if (!eligible) {
                retainedWriteRows.push_back(writeRow);
                continue;
            }

            const QString castId = map.value(QStringLiteral("castId")).toString();
            const bool confirmed = map.value(QStringLiteral("writeState")).toString()
                == QStringLiteral("confirmed");
            bool authoritative = false;
            if (confirmed && !castId.isEmpty()) {
                for (const auto& row : rows) {
                    if (canonicalCastKey(row.toMap().value(QStringLiteral("castId")).toString())
                        == canonicalCastKey(castId)) {
                        authoritative = true;
                        break;
                    }
                }
            }
            if (!authoritative) {
                retainedWriteRows.push_back(writeRow);
                merged.push_back(writeRow);
            }
        }
        m_writeRows = std::move(retainedWriteRows);
        for (const auto& row : rows) {
            const QString castId = row.toMap().value(QStringLiteral("castId")).toString();
            bool duplicate = false;
            for (const auto& writeRow : m_writeRows) {
                if (!castId.isEmpty() &&
                    canonicalCastKey(writeRow.toMap().value(QStringLiteral("castId")).toString())
                        == canonicalCastKey(castId)) {
                    duplicate = true;
                    break;
                }
            }
            if (!duplicate) { merged.push_back(row); }
        }
        m_rows = std::move(merged);
    } else {
        m_rows = std::move(rows);
    }
    deduplicateCastRows(m_rows);
    if (incrementalFeedPage) {
        // Already-visible rows retain their hydrated quotes, follower state,
        // reactions and media. Mutating every previous QVariantMap here used
        // to detach/copy all prior rows for each newly appended page.
        for (const qsizetype index : touchedPaginationRows) {
            if (index < 0 || index >= m_rows.size()) {
                continue;
            }
            auto row = m_rows.at(index).toMap();
            applyReferencePreviewCache(row, m_referencedPreviewCache);
            applyViewerReactionSnapshotTo(row, m_viewerReactionSnapshot);
            applyReactionOverrides(row, m_reactionOverrides);
            applyFollowingOverride(row, m_followOverrides);
            m_rows[index] = std::move(row);
        }
    } else {
        // Surface replacements, cached refreshes and locally authored rows
        // continue to receive a complete authority/override reconciliation.
        for (QVariant& value : m_rows) {
            QVariantMap row = value.toMap();
            applyReferencePreviewCache(row, m_referencedPreviewCache);
            value = std::move(row);
        }
        applyViewerReactionSnapshotTo(m_rows, m_viewerReactionSnapshot);
        applyReactionOverrides(m_rows, m_reactionOverrides);
        applyFollowingOverrides(m_rows, m_followOverrides);
    }
    m_next = std::move(next);
    if (m_activeView == QStringLiteral("profile") && m_profileFid != 0) {
        const QString key = profileCacheKey(m_profileFid, m_profileFeed);
        m_profileListCache.insert(key, m_rows);
        m_profileNextCache.insert(key, m_next);
    }
    m_statusText = std::move(status);
    if (!busy) {
        m_errorText = std::move(error);
        m_diagnosticText = std::move(diagnostic);
        m_sourceUnavailable = sourceUnavailable;
    }
    m_isBusy = busy;
    m_isStale = stale;
    publishRowsChanged();
    emit stateChanged();
    if (preserveWarmTail && !m_pendingFeedRows.isEmpty()) {
        revealPendingPosts();
    }
}


void PresentationBridge::applyExplorerArtRows(QVariantList rows, const bool busy)
{
    QHash<QString, qsizetype> existing{};
    existing.reserve(m_explorerArtRows.size() + rows.size());
    for (qsizetype index = 0; index < m_explorerArtRows.size(); ++index) {
        const QString castId = m_explorerArtRows.at(index).toMap().value(QStringLiteral("castId")).toString();
        if (!castId.isEmpty()) {
            existing.insert(castId, index);
        }
    }
    for (QVariant& value : rows) {
        QVariantMap row = value.toMap();
        const QString castId = row.value(QStringLiteral("castId")).toString();
        if (castId.isEmpty()) {
            continue;
        }
        if (const auto found = existing.constFind(castId); found != existing.cend()) {
            m_explorerArtRows[*found] = std::move(row);
        } else {
            existing.insert(castId, m_explorerArtRows.size());
            m_explorerArtRows.push_back(std::move(row));
        }
    }
    std::sort(m_explorerArtRows.begin(), m_explorerArtRows.end(), [](const QVariant& left, const QVariant& right) {
        return left.toMap().value(QStringLiteral("createdAtMs")).toLongLong()
            > right.toMap().value(QStringLiteral("createdAtMs")).toLongLong();
    });
    m_explorerArtBusy = busy;
    emit stateChanged();
}

void PresentationBridge::applyReferencedCastPreview(QString castId, QVariantMap preview)
{
    applyReferencedCastPreviews({PendingReferencePreview{std::move(castId), std::move(preview), {}}});
}

void PresentationBridge::queueReferencedCastPreview(
    QString castId, QVariantMap preview, std::function<bool()> isCurrent)
{
    if (castId.isEmpty() || preview.isEmpty() || (isCurrent && !isCurrent())) return;
    m_pendingReferencePreviews.append({std::move(castId), std::move(preview), std::move(isCurrent)});
    // Yield to input and render delivery between bounded publication batches.
    if (m_referenceFlushScheduled) return;
    m_referenceFlushScheduled = true;
    QTimer::singleShot(12, this, [this] { flushReferencedCastPreviews(); });
}

void PresentationBridge::flushReferencedCastPreviews()
{
    m_referenceFlushScheduled = false;
    constexpr qsizetype maximumBatch = 24;
    const auto count = std::min(maximumBatch, m_pendingReferencePreviews.size());
    auto batch = m_pendingReferencePreviews.first(count);
    m_pendingReferencePreviews.remove(0, count);
    applyReferencedCastPreviews(std::move(batch));
    if (!m_pendingReferencePreviews.isEmpty() && !m_referenceFlushScheduled) {
        m_referenceFlushScheduled = true;
        QTimer::singleShot(12, this, [this] { flushReferencedCastPreviews(); });
    }
}

void PresentationBridge::applyReferencedCastPreviews(QList<PendingReferencePreview> updates)
{
    static const QLoggingCategory log{"genycaster.render.feedmodel", QtWarningMsg};
    QElapsedTimer clock;
    if (log.isDebugEnabled()) clock.start();
    QHash<QString, QList<qsizetype>> byKey;
    for (qsizetype i = 0; i < updates.size(); ++i) {
        auto& update = updates[i];
        if (update.isCurrent && !update.isCurrent()) continue;
        update.castId = canonicalCastKey(std::move(update.castId));
        if (update.castId.isEmpty() || update.preview.isEmpty()) continue;
        auto& preview = update.preview;
        const auto& targetKey = update.castId;
        preview.insert(QStringLiteral("resolved"), true);
        if (!m_referencedPreviewCache.contains(targetKey) && m_referencedPreviewCache.size() >= 256)
            m_referencedPreviewCache.clear();
        m_referencedPreviewCache.insert(targetKey, preview);
        byKey[targetKey].append(i);
    }
    if (byKey.isEmpty()) return;
    // A revision is an invalidation token, not a lossy serialization of
    // selected preview fields. Equal embed counts can hide different media,
    // and viewer-only changes also have to invalidate their exact row.
    // Share one bounded-size token across changed rows in this transaction;
    // unchanged rows never receive it, including duplicate completions.
    const QString liveRevision = QStringLiteral("reference:%1").arg(++m_referenceRevisionSequence);
    const auto patchEmbeds = [](QVariantMap& row, const QString& targetKey,
                                const QVariantMap& preview) -> bool {
        const QVariantList existing = row.value(QStringLiteral("embeds")).toList();
        if (existing.isEmpty())
            return false;
        QVariantList embeds = existing;
        bool changed = false;
        for (qsizetype index = 0; index < embeds.size(); ++index) {
            QVariantMap embed = embeds[index].toMap();
            if (embed.value(QStringLiteral("kind")).toString() != QStringLiteral("cast-reference") ||
                canonicalCastKey(embed.value(QStringLiteral("castId")).toString()) != targetKey) {
                continue;
            }
            for (auto it = preview.cbegin(); it != preview.cend(); ++it) {
                if (it.key() != QStringLiteral("kind")) {
                    embed.insert(it.key(), it.value());
                }
            }
            embed.insert(QStringLiteral("kind"), QStringLiteral("cast-reference"));
            if (embed != existing.at(index).toMap()) {
                embeds[index] = std::move(embed);
                changed = true;
            }
        }
        if (changed) {
            row.insert(QStringLiteral("embeds"), std::move(embeds));
        }
        return changed;
    };

    // One read-only pass per surface. Only rows that actually reference a
    // completed target detach; matching updates keep their arrival order.
    const auto patchRow = [&](QVariantMap& row) {
        const QString parent = canonicalCastKey(row.value(QStringLiteral("parentCastId")).toString());
        QList<qsizetype> matching = byKey.value(parent);
        const auto embeds = row.value(QStringLiteral("embeds")).toList();
        for (const auto& value : embeds) {
            const auto embed = value.toMap();
            if (embed.value(QStringLiteral("kind")).toString() == QStringLiteral("cast-reference"))
                matching.append(byKey.value(canonicalCastKey(embed.value(QStringLiteral("castId")).toString())));
        }
        if (matching.isEmpty()) return false;
        std::sort(matching.begin(), matching.end());
        matching.erase(std::unique(matching.begin(), matching.end()), matching.end());
        bool changed = false;
        for (const auto i : std::as_const(matching)) {
            const auto& update = updates.at(i);
            bool patched = false;
            if (parent == update.castId
                && row.value(QStringLiteral("parentPreview")).toMap() != update.preview) {
                row.insert(QStringLiteral("parentPreview"), update.preview);
                patched = true;
            }
            patched = patchEmbeds(row, update.castId, update.preview) || patched;
            changed |= patched;
        }
        if (changed)
            row.insert(QStringLiteral("_referencedRevision"), liveRevision);
        return changed;
    };
    const auto patchRows = [&](QVariantList& rows) {
        bool listChanged = false;
        for (qsizetype index = 0; index < rows.size(); ++index) {
            auto row = rows.at(index).toMap();
            if (patchRow(row)) {
                rows[index] = std::move(row);
                listChanged = true;
            }
        }
        return listChanged;
    };
    const bool changedRows = patchRows(m_rows);
    // A refresh can intentionally hold newer rows behind the X-style banner.
    // Hydration does not change the buffer's count or any read/status property.
    const bool changedPending = patchRows(m_pendingFeedRows);

    // Apply ordered evidence to nested replies too: an earlier update may
    // carry fields absent from the latest partial preview of the same cast.
    const auto patchDetail = [&](auto&& self, QVariantMap& row) -> bool {
        bool updated = patchRow(row);
        auto replies = row.value(QStringLiteral("threadReplies")).toList();
        bool repliesChanged = false;
        for (qsizetype i = 0; i < replies.size(); ++i) {
            auto reply = replies.at(i).toMap();
            if (self(self, reply)) {
                replies[i] = std::move(reply);
                repliesChanged = true;
            }
        }
        if (repliesChanged) row.insert(QStringLiteral("threadReplies"), std::move(replies));
        return updated || repliesChanged;
    };
    bool changedDetail = patchDetail(patchDetail, m_detail);
    // A quoted cast or parent in a nested reply must invalidate the active
    // detail view even when the root cast itself has no matching reference.
    // Unchanged nested branches retain their existing shared QVariant state.
    changedDetail = applyReferencePreviewCache(m_detail, m_referencedPreviewCache, liveRevision)
        || changedDetail;

    // The rows property already owns its own NOTIFY signal. Replaying the
    // broad state signal for feed-only (or buffered-only) evidence wakes
    // navigation, account, write and detail bindings that did not change.
    if (changedRows) publishRowsChanged();
    if (changedDetail) emit stateChanged();
    if (clock.isValid())
        qCDebug(log) << "referenceBatch" << "updates" << updates.size()
                     << "targets" << byKey.size() << "rows" << m_rows.size()
                     << "published" << changedRows << "detailChanged" << changedDetail
                     << "pendingChanged" << changedPending << "durationMs" << clock.nsecsElapsed() / 1e6;
}

void PresentationBridge::applyDetail(QString view, QVariantMap detail, QString status,
    QString error, QString diagnostic, const bool busy, const bool stale, const bool sourceUnavailable)
{
    // Network/cache results are snapshots, not navigation commands. A delayed
    // Profile request MUST NOT reopen a profile after Back has returned to a
    // Cast, and a delayed Cast response must not replace a newly opened profile.
    if ((view == QStringLiteral("profile") || view == QStringLiteral("cast"))
        && m_activeView != view)
        return;
    // Likewise, a late result from a previous Cast must not overwrite the
    // currently requested Cast during nested quote/mention navigation.
    if (view == QStringLiteral("cast") && !m_currentCastId.isEmpty()) {
        const QString receivedCastId = detail.value(QStringLiteral("castId")).toString();
        if (!receivedCastId.isEmpty()
            && receivedCastId.compare(m_currentCastId, Qt::CaseInsensitive) != 0)
            return;
    }

    // An older asynchronous profile result must never replace the requested
    // FID after Back/forward navigation. The view's identity is established
    // by openProfileFid/openMyProfile, not by whichever network replies last.
    const auto receivedFid = detail.value(QStringLiteral("fid")).toULongLong();
    if (view == QStringLiteral("profile") && m_activeView == QStringLiteral("profile")
        && m_profileFid != 0 && receivedFid != 0 && receivedFid != m_profileFid)
        return;

    // A cache miss or failed profile refresh is not evidence that a resolved
    // identity has zero followers or no avatar. Preserve only the matching
    // profile's prior known metadata; openProfileFid clears the detail when
    // changing to an uncached FID, so another account cannot leak through.
    if (view == QStringLiteral("profile") && detail.isEmpty()
        && m_activeView == QStringLiteral("profile")
        && m_profileFid != 0
        && m_detail.value(QStringLiteral("fid")).toULongLong() == m_profileFid) {
        detail = m_detail;
    }
    m_activeView = std::move(view);
    m_detail = std::move(detail);
    if (m_activeView == QStringLiteral("cast"))
        applyReferencePreviewCache(m_detail, m_referencedPreviewCache);
    if (m_activeView == QStringLiteral("profile")) {
        const qulonglong resolvedProfileFid = m_detail.value(QStringLiteral("fid")).toULongLong();
        if (resolvedProfileFid != 0) {
            m_profileFid = resolvedProfileFid;
        }
    }
    applyViewerReactionSnapshotTo(m_detail, m_viewerReactionSnapshot);
    applyReactionOverrides(m_detail, m_reactionOverrides);
    applyFollowingOverride(m_detail, m_followOverrides);
    if (m_activeView == QStringLiteral("profile")) {
        applyFollowsMeSnapshot(m_detail, m_followsMeSnapshot);
        // Viewer-specific block relations are sourced from the selected
        // protocol, never from unauthenticated public profile metadata.
        m_detail.remove(QStringLiteral("blockedByMe"));
        m_detail.remove(QStringLiteral("blockedByMeKnown"));
        m_detail.remove(QStringLiteral("blocksMe"));
        m_detail.remove(QStringLiteral("blocksMeKnown"));
        const QString key = QString::number(m_detail.value(QStringLiteral("fid")).toULongLong());
        const QVariantMap& outbound = m_blockOverrides.contains(key)
            ? m_blockOverrides : m_blockByMeSnapshot;
        if (outbound.contains(key)) {
            m_detail.insert(QStringLiteral("blockedByMe"), outbound.value(key).toBool());
            m_detail.insert(QStringLiteral("blockedByMeKnown"), true);
        }
        if (m_blocksMeSnapshot.contains(key)) {
            m_detail.insert(QStringLiteral("blocksMe"), m_blocksMeSnapshot.value(key).toBool());
            m_detail.insert(QStringLiteral("blocksMeKnown"), true);
        }
    }
    if (m_activeView == QStringLiteral("profile") && m_profileFid != 0) {
        // Cached or wrong-network data cannot override the authenticated
        // owner's social counters. Only a completed, non-stale, protocol-pinned
        // profile read may populate its authoritative detail projection.
        if (m_profileIsOwnAccount && m_profileFid == m_accountFid
            && !busy && !stale && !sourceUnavailable
            && m_detail.value(QStringLiteral("socialCountsKnown")).toBool())
            m_ownProfileReadReady = true;
        // A provisional cross-network response must not poison the next
        // account-profile cache lookup while the scoped reader is refreshing.
        if (!m_profileIsOwnAccount || m_ownProfileReadReady)
            m_profileDetailCache.insert(m_profileFid, m_detail);
        if (m_profileFid == m_accountFid
            && m_profileIsOwnAccount && m_ownProfileReadReady) {
            m_accountProfile = m_detail;
            m_accountUsername = nativeCustodyAccount() ? QString{}
                : visibleProfileUsername(
                    m_accountProfile.value(QStringLiteral("username")).toString());
            const QString accountDisplayName =
                m_accountProfile.value(QStringLiteral("displayName")).toString();
            m_accountName = accountDisplayName.isEmpty() ? m_accountUsername : accountDisplayName;
            m_accountAvatarUrl = m_accountProfile.value(QStringLiteral("avatarUrl")).toString();
            emit authenticationStateChanged();
        }
    }
    m_statusText = std::move(status);
    if (!busy) {
        m_errorText = std::move(error);
        m_diagnosticText = std::move(diagnostic);
        m_sourceUnavailable = sourceUnavailable;
    }
    m_isBusy = busy;
    m_isStale = stale;
    emit stateChanged();

}


void PresentationBridge::applySearchFollowing(const qulonglong fid, const bool following)
{
    if (fid == 0) return;
    bool changed = false;
    for (auto& value : m_searchResults) {
        QVariantMap item = value.toMap();
        if (item.value(QStringLiteral("fid")).toULongLong() != fid) continue;
        item.insert(QStringLiteral("followingByMe"), following);
        item.insert(QStringLiteral("followingKnown"), true);
        applyFollowingOverride(item, m_followOverrides);
        value = std::move(item);
        changed = true;
    }
    if (changed) emit searchChanged();

    // A verified read updates the active profile as well as search results.
    // Previously outgoing checks only patched search, so Follow remained
    // hidden even after a successful profile relationship response.
    if (m_activeView == QStringLiteral("profile")
        && m_detail.value(QStringLiteral("fid")).toULongLong() == fid) {
        m_detail.insert(QStringLiteral("followingByMe"), following);
        m_detail.insert(QStringLiteral("followingKnown"), true);
        applyFollowingOverride(m_detail, m_followOverrides);
        m_profileDetailCache.insert(fid, m_detail);
        emit stateChanged();
    }
}

void PresentationBridge::applyProfileBlockRelation(
    const qulonglong fid, const bool outgoing, const bool blocked)
{
    if (!m_isAuthenticated || fid == 0U || fid == m_accountFid) return;
    const QString key = QString::number(fid);
    if (outgoing) {
        // Confirmed local writes take precedence over an older node index.
        if (!m_blockOverrides.contains(key))
            m_blockByMeSnapshot.insert(key, blocked);
    } else {
        m_blocksMeSnapshot.insert(key, blocked);
    }
    if (m_activeView == QStringLiteral("profile")
        && m_detail.value(QStringLiteral("fid")).toULongLong() == fid) {
        if (outgoing) {
            const bool effective = m_blockOverrides.contains(key)
                ? m_blockOverrides.value(key).toBool() : blocked;
            m_detail.insert(QStringLiteral("blockedByMe"), effective);
            m_detail.insert(QStringLiteral("blockedByMeKnown"), true);
        } else {
            m_detail.insert(QStringLiteral("blocksMe"), blocked);
            m_detail.insert(QStringLiteral("blocksMeKnown"), true);
        }
        m_profileDetailCache.insert(fid, m_detail);
        emit stateChanged();
    }
}

void PresentationBridge::applyProfileFollowsMe(const qulonglong fid, const bool followsMe)
{
    if (fid == 0U) {
        return;
    }

    const QString key = QString::number(fid);
    m_followsMeSnapshot.insert(key, followsMe);
    for (auto& value : m_searchResults) {
        QVariantMap item = value.toMap();
        applyFollowsMeSnapshot(item, m_followsMeSnapshot);
        value = std::move(item);
    }
    emit searchChanged();

    bool changed = false;
    if (m_activeView == QStringLiteral("profile")
        && m_detail.value(QStringLiteral("fid")).toULongLong() == fid) {
        m_detail.insert(QStringLiteral("followsMe"), followsMe);
        m_detail.insert(QStringLiteral("followsMeKnown"), true);
        changed = true;
    }

    if (m_profileDetailCache.contains(fid)) {
        QVariantMap cached = m_profileDetailCache.value(fid);
        cached.insert(QStringLiteral("followsMe"), followsMe);
        cached.insert(QStringLiteral("followsMeKnown"), true);
        m_profileDetailCache.insert(fid, std::move(cached));
    }

    if (changed) {
        emit stateChanged();
    }
}

void PresentationBridge::applyVerificationFixture()
{
    // Visual/smoke tests must represent a settled signed-out account state.
    // Without this, AppShell.shellContent stays invisible and grabWindow()
    // captures only Theme.background even when Qt Quick itself renders fine.
    m_authenticationStateObserved = true;
    m_setupBypassedForVerification = true;
    m_runtimeReady = true;
    m_hasReadActivity = true;
    m_feedStarted = true;
    m_identityFid = 6841;
    m_identityName = QStringLiteral("Protocol Field Notes");
    m_statusText = qtTrId("genycaster.bridge.cached_refreshing_in_background");
    m_isBusy = true;
    m_isStale = true;
    m_networkReachabilityKnown = true;
    m_isOffline = false;
    m_sourceUnavailable = false;
    m_diagnosticText.clear();
    const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
    m_rows = {
        QVariantMap{{QStringLiteral("castId"), QStringLiteral("0x01")}, {QStringLiteral("author"), QStringLiteral("alice")}, {QStringLiteral("displayName"), QStringLiteral("Alice Lin")}, {QStringLiteral("text"), QStringLiteral("Native clients feel different when the cache is the product, not a fallback.")}, {QStringLiteral("createdAtMs"), nowMs - 120'000}, {QStringLiteral("replyCount"), 12}, {QStringLiteral("recastCount"), 4}, {QStringLiteral("likeCount"), 86}, {QStringLiteral("embeds"), QVariantList{QVariantMap{{QStringLiteral("kind"), QStringLiteral("url")}, {QStringLiteral("url"), QStringLiteral("https://example.com/native-client")}}}}},
        QVariantMap{{QStringLiteral("castId"), QStringLiteral("0x02")}, {QStringLiteral("author"), QStringLiteral("builders")}, {QStringLiteral("displayName"), QStringLiteral("Farcaster Builders")}, {QStringLiteral("text"), QStringLiteral("Channel telemetry is flowing through canonical local state.")}, {QStringLiteral("createdAtMs"), nowMs - 480'000}},
        QVariantMap{{QStringLiteral("castId"), QStringLiteral("0x03")}, {QStringLiteral("author"), QStringLiteral("violet")}, {QStringLiteral("displayName"), QStringLiteral("Violet")}, {QStringLiteral("text"), QStringLiteral("The network can disappear. The reading surface should not.")}, {QStringLiteral("createdAtMs"), nowMs - 840'000}},
        QVariantMap{{QStringLiteral("castId"), QStringLiteral("0x04")}, {QStringLiteral("author"), QStringLiteral("cinephile")}, {QStringLiteral("displayName"), QStringLiteral("Cinephile Daily")}, {QStringLiteral("text"), QStringLiteral("Direct video plays inline inside Genycaster — no external browser required.")}, {QStringLiteral("createdAtMs"), nowMs - 960'000}, {QStringLiteral("embeds"), QVariantList{QVariantMap{{QStringLiteral("kind"), QStringLiteral("video")}, {QStringLiteral("url"), QStringLiteral("https://example.com/clips/demo.mp4")}, {QStringLiteral("host"), QStringLiteral("example.com")}, {QStringLiteral("fileName"), QStringLiteral("demo.mp4")}, {QStringLiteral("imageSource"), QString{}}, {QStringLiteral("hasPreviewImage"), false}}}}},
    };
    m_next = QStringLiteral("fixture-next");
    publishRowsChanged();
    emit runtimeStateChanged();
    emit authenticationStateChanged();
    emit setupStateChanged();
    emit stateChanged();
}
