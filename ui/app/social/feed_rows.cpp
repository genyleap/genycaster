#include "feed_rows.hpp"
#include "viewport_work_budget.hpp"

#include <QByteArray>
#include <QDebug>
#include <QString>
#include <QVariant>
#include <QTimer>
#include <QSet>
#include <QElapsedTimer>
#include <QLoggingCategory>

#include <chrono>
#include <limits>

namespace {
Q_LOGGING_CATEGORY(masonryWorkLog, "genycaster.render.masonry", QtWarningMsg)
Q_LOGGING_CATEGORY(feedModelWorkLog, "genycaster.render.feedmodel", QtWarningMsg)

// Scope is stack-owned by a single GUI-thread reconciliation. The native
// model transaction includes synchronous Qt/QML observers, not GPU time.
struct FeedModelTrace final {
    struct Phase {
        qint64 ns{0};
        int calls{0};
    };
    explicit FeedModelTrace(int previous, qsizetype requested)
        : before(previous), input(requested)
    {
        if (enabled) clock.start();
    }
    ~FeedModelTrace()
    {
        if (!enabled || clock.elapsed() < 8) return;
        const auto ms = [](const Phase& p) { return static_cast<double>(p.ns) / 1e6; };
        qCDebug(feedModelWorkLog) << "reconcile"
            << "before" << before << "input" << input << "after" << after
            << "totalMs" << static_cast<double>(clock.nsecsElapsed()) / 1e6
            << "resetMs" << ms(reset) << "resets" << reset.calls
            << "removeMs" << ms(remove) << "removes" << remove.calls
            << "insertMs" << ms(insert) << "inserts" << insert.calls
            << "moveMs" << ms(move) << "moves" << move.calls
            << "rolesMs" << ms(roles) << "roleSignals" << roles.calls
            << "slowRoleMs" << static_cast<double>(slowRoleNs) / 1e6
            << "slowRoleMask" << slowRoleMask
            << "countMs" << ms(count) << "countSignals" << count.calls;
    }
    template<class Action>
    void measure(Phase& phase, Action&& action)
    {
        if (!enabled) {
            action();
            return;
        }
        const auto start = clock.nsecsElapsed();
        action();
        phase.ns += clock.nsecsElapsed() - start;
        ++phase.calls;
    }
    const bool enabled{feedModelWorkLog().isDebugEnabled()};
    QElapsedTimer clock;
    int before;
    qsizetype input;
    int after{0};
    Phase reset, remove, insert, move, roles, count;
    qint64 slowRoleNs{0};
    int slowRoleMask{0};
};
}

#include <algorithm>
#include <cmath>
#include <utility>

FeedRowsModel::FeedRowsModel(QObject* const parent) : QAbstractListModel(parent) {}

void FeedRowsModel::updateFilterOptions(const QVariantList& source)
{
    QSet<QString> signers;
    QSet<QString> apps;
    const auto asciiDigit = [](QChar c) { return c >= u'0' && c <= u'9'; };
    const auto asciiHex = [&asciiDigit](QChar c) {
        return asciiDigit(c) || (c >= u'a' && c <= u'f');
    };
    for (const auto& value : source) {
        const auto row = value.toMap();
        auto signer = row.value(QStringLiteral("signerPublicKeyHex")).toString().toLower();
        if (signer.size() == 66 && signer.startsWith(QStringLiteral("0x"))
            && std::all_of(signer.cbegin() + 2, signer.cend(), asciiHex))
            signers.insert(std::move(signer));
        auto fid = row.value(QStringLiteral("sourceAppFid")).toString();
        if (!fid.isEmpty() && fid.front() >= u'1' && fid.front() <= u'9'
            && std::all_of(fid.cbegin() + 1, fid.cend(), asciiDigit))
            apps.insert(std::move(fid));
    }
    auto nextSigners = signers.values();
    std::sort(nextSigners.begin(), nextSigners.end());
    auto nextApps = apps.values();
    // FIDs are decimal strings at the presentation boundary. Sort by
    // magnitude without converting through QML's floating-point numbers.
    std::sort(nextApps.begin(), nextApps.end(), [](const QString& a, const QString& b) {
        return a.size() == b.size() ? a < b : a.size() < b.size();
    });
    const bool signersChanged = m_signerKeys != nextSigners;
    const bool appsChanged = m_appFids != nextApps;
    m_signerKeys = std::move(nextSigners);
    m_appFids = std::move(nextApps);
    if (signersChanged) emit signerKeysChanged();
    if (appsChanged) emit appFidsChanged();
}

int FeedRowsModel::count() const noexcept { return static_cast<int>(m_rows.size()); }

int FeedRowsModel::rowCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : count();
}

QVariant FeedRowsModel::data(const QModelIndex& index, const int role) const
{
    if (!index.isValid() || index.parent().isValid() ||
        index.row() < 0 || index.row() >= count() || index.column() != 0) {
        return {};
    }
    const Row& row = m_rows.at(index.row());
    switch (role) {
    case StableKeyRole: return row.stableKey;
    case RevisionKeyRole: return row.revisionKey;
    case PresentationKindRole: return row.presentationKind;
    case MediaLayoutKindRole: return row.mediaLayoutKind;
    default: return {};
    }
}

QHash<int, QByteArray> FeedRowsModel::roleNames() const
{
    return {
        {StableKeyRole, QByteArrayLiteral("stableKey")},
        {RevisionKeyRole, QByteArrayLiteral("revisionKey")},
        {PresentationKindRole, QByteArrayLiteral("presentationKind")},
        {MediaLayoutKindRole, QByteArrayLiteral("mediaLayoutKind")},
    };
}

FeedRowsModel::Row FeedRowsModel::fromMap(const QVariantMap& value)
{
    return Row{
        .stableKey = value.value(QStringLiteral("stableKey")).toString(),
        .revisionKey = value.value(QStringLiteral("revisionKey")).toString(),
        .presentationKind = value.value(QStringLiteral("presentationKind")).toString(),
        .mediaLayoutKind = value.value(QStringLiteral("mediaLayoutKind")).toString(),
    };
}

QVariantMap FeedRowsModel::toMap(const Row& row)
{
    return {
        {QStringLiteral("stableKey"), row.stableKey},
        {QStringLiteral("revisionKey"), row.revisionKey},
        {QStringLiteral("presentationKind"), row.presentationKind},
        {QStringLiteral("mediaLayoutKind"), row.mediaLayoutKind},
    };
}

QVariantMap FeedRowsModel::get(const int index) const
{
    if (index < 0 || index >= count()) return {};
    return toMap(m_rows.at(index));
}

int FeedRowsModel::indexForKey(const QString& key, const bool ignoreCase) const
{
    if (key.isEmpty()) return -1;
    const auto sensitivity = ignoreCase ? Qt::CaseInsensitive : Qt::CaseSensitive;
    for (int i = 0; i < count(); ++i)
        if (m_rows.at(i).stableKey.compare(key, sensitivity) == 0) return i;
    return -1;
}

QString FeedRowsModel::keyAt(const int index) const
{
    return index >= 0 && index < count() ? m_rows.at(index).stableKey : QString{};
}

void FeedRowsModel::clear()
{
    if (m_rows.isEmpty()) return;
    beginResetModel();
    m_rows.clear();
    endResetModel();
    emit countChanged();
}

void FeedRowsModel::append(const QVariantMap& row) { insert(count(), row); }

void FeedRowsModel::insert(const int index, const QVariantMap& row)
{
    if (index < 0 || index > count()) return;
    const Row converted = fromMap(row);
    if (converted.stableKey.isEmpty()) return;
    beginInsertRows({}, index, index);
    m_rows.insert(index, converted);
    endInsertRows();
    emit countChanged();
}

void FeedRowsModel::remove(const int index)
{
    if (index < 0 || index >= count()) return;
    beginRemoveRows({}, index, index);
    m_rows.removeAt(index);
    endRemoveRows();
    emit countChanged();
}

void FeedRowsModel::move(const int from, const int to, const int amount)
{
    // from/to/amount are QML-callable signed integers. Validate without
    // first adding them: INT_MAX + positive amount is signed-overflow UB,
    // even when the resulting range would be rejected afterwards.
    const int rowCount = count();
    if (amount <= 0 || from < 0 || to < 0 || from >= rowCount
        || to >= rowCount || amount > rowCount - from
        || amount > rowCount - to || from == to) {
        return;
    }
    const int destinationChild = from < to ? to + amount : to;
    if (!beginMoveRows({}, from, from + amount - 1, {}, destinationChild)) return;
    QList<Row> moved{};
    moved.reserve(amount);
    for (int offset = 0; offset < amount; ++offset)
        moved.append(m_rows.at(from + offset));
    for (int offset = 0; offset < amount; ++offset)
        m_rows.removeAt(from);
    for (int offset = 0; offset < amount; ++offset)
        m_rows.insert(to + offset, std::move(moved[offset]));
    endMoveRows();
}

void FeedRowsModel::setProperty(const int index, const QString& role, const QVariant& value)
{
    if (index < 0 || index >= count()) return;
    Row& row = m_rows[index];
    const QString updated = value.toString();
    int roleId{};
    QString* destination{};
    if (role == QStringLiteral("revisionKey")) {
        roleId = RevisionKeyRole;
        destination = &row.revisionKey;
    } else if (role == QStringLiteral("presentationKind")) {
        roleId = PresentationKindRole;
        destination = &row.presentationKind;
    } else if (role == QStringLiteral("mediaLayoutKind")) {
        roleId = MediaLayoutKindRole;
        destination = &row.mediaLayoutKind;
    } else {
        // Stable identity is immutable. A new ID requires a structural update.
        return;
    }
    if (*destination == updated) return;
    *destination = updated;
    const QModelIndex changed = createIndex(index, 0);
    emit dataChanged(changed, changed, {roleId});
}

bool FeedRowsModel::appendContinuation(const QStringList& prefixKeys,
                                       const QVariantList& suffix)
{
    if (prefixKeys.size() != m_rows.size() || suffix.isEmpty())
        return false;
    QSet<QString> keys;
    keys.reserve(prefixKeys.size() + suffix.size());
    for (qsizetype i = 0; i < prefixKeys.size(); ++i) {
        if (prefixKeys.at(i) != m_rows.at(i).stableKey)
            return false;
        keys.insert(prefixKeys.at(i));
    }
    QList<Row> additions;
    additions.reserve(suffix.size());
    for (const QVariant& value : suffix) {
        Row row = fromMap(value.toMap());
        if (row.stableKey.isEmpty() || keys.contains(row.stableKey))
            return false;
        keys.insert(row.stableKey);
        additions.append(std::move(row));
    }
    const int first = count();
    if (additions.size() > std::numeric_limits<int>::max() - first)
        return false;
    beginInsertRows({}, first, first + static_cast<int>(additions.size()) - 1);
    m_rows.append(additions);
    endInsertRows();
    emit countChanged();
    return true;
}

bool FeedRowsModel::reconcile(const QVariantList& rows)
{
    FeedModelTrace trace{count(), rows.size()};
    QList<Row> incoming{};
    incoming.reserve(rows.size());
    QHash<QString, bool> seen{};
    // Reconciliation always knows its upper bound. Reserving once avoids
    // repeated hash-table reallocation as long feeds are hydrated.
    seen.reserve(rows.size());
    for (const QVariant& value : rows) {
        Row row = fromMap(value.toMap());
        if (row.stableKey.isEmpty() || seen.contains(row.stableKey)) continue;
        seen.insert(row.stableKey, true);
        incoming.append(std::move(row));
    }
    trace.after = static_cast<int>(incoming.size());
    const auto notifyCount = [this, &trace] {
        trace.measure(trace.count, [this] { emit countChanged(); });
    };
    if (incoming.isEmpty()) {
        if (m_rows.isEmpty()) return false;
        trace.measure(trace.reset, [this] {
            beginResetModel();
            m_rows.clear();
            endResetModel();
        });
        notifyCount();
        return true;
    }
    if (m_rows.isEmpty()) {
        // Initial publication is an insertion, not a reset of an empty view.
        // Keep the existing inline header and footer alive.
        trace.measure(trace.insert, [this, &incoming] {
            beginInsertRows({}, 0, static_cast<int>(incoming.size()) - 1);
            m_rows = std::move(incoming);
            endInsertRows();
        });
        notifyCount();
        return true;
    }

    // When hydration or reaction updates preserve stable row order, avoid
    // constructing the old-key hash and running the general
    // insert/move search when only a few primitive roles changed. Notifications
    // remain strictly per-role so a like cannot rebuild sibling media.
    const auto updateRoles = [this](const int index, const Row& desired) {
        Row& current = m_rows[index];
        QList<int> changedRoles{};
        if (current.revisionKey != desired.revisionKey) {
            current.revisionKey = desired.revisionKey;
            changedRoles.append(RevisionKeyRole);
        }
        if (current.presentationKind != desired.presentationKind) {
            current.presentationKind = desired.presentationKind;
            changedRoles.append(PresentationKindRole);
        }
        if (current.mediaLayoutKind != desired.mediaLayoutKind) {
            current.mediaLayoutKind = desired.mediaLayoutKind;
            changedRoles.append(MediaLayoutKindRole);
        }
        return changedRoles;
    };
    const auto notifyRoles = [this, &trace](int first, int last, const QList<int>& roles) {
        if (roles.isEmpty()) return;
        const auto before = trace.roles.ns;
        trace.measure(trace.roles, [&] {
            emit dataChanged(createIndex(first, 0), createIndex(last, 0), roles);
        });
        const auto duration = trace.roles.ns - before;
        if (trace.enabled && duration > trace.slowRoleNs) {
            trace.slowRoleNs = duration;
            trace.slowRoleMask = (roles.contains(RevisionKeyRole) ? 1 : 0)
                | (roles.contains(PresentationKindRole) ? 2 : 0)
                | (roles.contains(MediaLayoutKindRole) ? 4 : 0);
        }
    };
    if (incoming.size() == m_rows.size()
        && std::equal(incoming.cbegin(), incoming.cend(), m_rows.cbegin(),
                      [](const Row& next, const Row& current) {
                          return next.stableKey == current.stableKey;
                      })) {
        // Batch adjacent revision-only updates. Do not combine structural
        // media/presentation role changes: DelegateChooser can replace the
        // delegate when a media role changes. Never signal unchanged rows.
        int firstRevision = -1;
        const QList<int> revisionOnly{RevisionKeyRole};
        const auto flushRevisions = [&](int last) {
            if (firstRevision >= 0) {
                notifyRoles(firstRevision, last, revisionOnly);
                firstRevision = -1;
            }
        };
        for (int index = 0; index < incoming.size(); ++index) {
            const auto roles = updateRoles(index, incoming.at(index));
            if (roles == revisionOnly) {
                if (firstRevision < 0) firstRevision = index;
            } else {
                flushRevisions(index - 1);
                notifyRoles(index, index, roles);
            }
        }
        flushRevisions(count() - 1);
        return false;
    }

    // Provider/audience switches with almost no common IDs should not
    // dispatch thousands of insert/move notifications to the scene graph.
    QHash<QString, bool> oldKeys{};
    oldKeys.reserve(m_rows.size());
    for (const Row& row : std::as_const(m_rows)) oldKeys.insert(row.stableKey, true);
    int retained = 0;
    int displaced = 0;
    for (int i = 0; i < incoming.size(); ++i) {
        if (oldKeys.contains(incoming.at(i).stableKey)) ++retained;
        if (i >= m_rows.size() || m_rows.at(i).stableKey != incoming.at(i).stableKey)
            ++displaced;
    }
    // Preserve the original 75% threshold without multiplying a large
    // qsizetype by three (including 32-bit WASM).
    const auto resetDisplacementThreshold =
        (incoming.size() / 4) * 3 + (incoming.size() % 4) * 3 / 4;
    // For ordinary viewport-sized feeds, preserve even one surviving
    // identity. Reset invalidates every delegate and pending incubation,
    // whereas the incremental path can preserve that cast and its media.
    // Large, heavily displaced snapshots retain the reset escape hatch.
    const bool largeReplacement = std::max(m_rows.size(), incoming.size()) > 512;
    if (retained == 0
        || (largeReplacement
            && static_cast<qint64>(retained) * 4 < std::min(m_rows.size(), incoming.size()))
        || (incoming.size() > 512 && displaced > resetDisplacementThreshold)) {
        const bool countWillChange = m_rows.size() != incoming.size();
        trace.measure(trace.reset, [this, &incoming] {
            beginResetModel();
            m_rows = std::move(incoming);
            endResetModel();
        });
        if (countWillChange) notifyCount();
        return true;
    }

    const auto previousCount = m_rows.size();
    // Remove obsolete contiguous ranges first. Retained stable IDs keep
    // their persistent indexes and new rows never overlap departed ones.
    for (int end = static_cast<int>(m_rows.size()) - 1; end >= 0;) {
        if (seen.contains(m_rows.at(end).stableKey)) {
            --end;
            continue;
        }
        int first = end;
        while (first > 0 && !seen.contains(m_rows.at(first - 1).stableKey))
            --first;
        trace.measure(trace.remove, [&] {
            beginRemoveRows({}, first, end);
            m_rows.remove(first, end - first + 1);
            endRemoveRows();
        });
        end = first - 1;
    }
    for (int i = 0; i < incoming.size(); ++i) {
        const Row& desired = incoming.at(i);
        if (i >= m_rows.size() || m_rows.at(i).stableKey != desired.stableKey) {
            int found = -1;
            if (oldKeys.contains(desired.stableKey)) {
                for (int search = i + 1; search < m_rows.size(); ++search) {
                    if (m_rows.at(search).stableKey == desired.stableKey) {
                        found = search;
                        break;
                    }
                }
            }
            if (found >= 0) {
                trace.measure(trace.move, [&] {
                    if (beginMoveRows({}, found, found, {}, i)) {
                        m_rows.move(found, i);
                        endMoveRows();
                    }
                });
            } else {
                // The old-key set distinguishes a contiguous run of new
                // identities from retained rows that must be moved.
                int end = i;
                while (end + 1 < incoming.size()
                       && !oldKeys.contains(incoming.at(end + 1).stableKey))
                    ++end;
                trace.measure(trace.insert, [&] {
                    beginInsertRows({}, i, end);
                    // Open the gap once instead of shifting the same suffix
                    // for every inserted row (notably a large prepend).
                    m_rows.insert(i, end - i + 1, Row{});
                    std::copy_n(incoming.cbegin() + i, end - i + 1, m_rows.begin() + i);
                    endInsertRows();
                });
                i = end;
                continue;
            }
        }
        notifyRoles(i, i, updateRoles(i, desired));
    }
    if (m_rows.size() > incoming.size()) {
        trace.measure(trace.remove, [&] {
            beginRemoveRows({}, static_cast<int>(incoming.size()), count() - 1);
            m_rows.resize(incoming.size());
            endRemoveRows();
        });
    }
    if (previousCount != m_rows.size()) notifyCount();
    return true;
}

MasonryWindowModel::MasonryWindowModel(QObject* const parent) : QAbstractListModel(parent) {}

int MasonryWindowModel::count() const noexcept { return static_cast<int>(m_window.size()); }

int MasonryWindowModel::rowCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : count();
}

QVariant MasonryWindowModel::data(const QModelIndex& index, const int role) const
{
    if (!index.isValid() || index.parent().isValid() || index.column() != 0
        || index.row() < 0 || index.row() >= count()) return {};
    const Slot& slot = m_window.at(index.row());
    switch (role) {
    case SourceIndexRole: return slot.sourceIndex;
    case StableKeyRole: return slot.key;
    case RevisionKeyRole: return slot.revision;
    case PresentationKindRole: return slot.kind;
    case MediaLayoutKindRole: return slot.media;
    case CardXRole: return slot.x;
    case CardYRole: return slot.y;
    case CardHeightRole: return slot.height;
    case RetiringRole: return slot.retiring;
    case ParkedRole: return slot.parked;
    default: return {};
    }
}

QHash<int, QByteArray> MasonryWindowModel::roleNames() const
{
    return {
        {SourceIndexRole, QByteArrayLiteral("sourceIndex")},
        {StableKeyRole, QByteArrayLiteral("stableKey")},
        {RevisionKeyRole, QByteArrayLiteral("revisionKey")},
        {PresentationKindRole, QByteArrayLiteral("presentationKind")},
        {MediaLayoutKindRole, QByteArrayLiteral("mediaLayoutKind")},
        {CardXRole, QByteArrayLiteral("cardX")},
        {CardYRole, QByteArrayLiteral("cardY")},
        {CardHeightRole, QByteArrayLiteral("cardHeight")},
        {RetiringRole, QByteArrayLiteral("retiring")},
        {ParkedRole, QByteArrayLiteral("parked")},
    };
}

FeedRowsModel* MasonryWindowModel::sourceModel() const noexcept { return m_source.data(); }

void MasonryWindowModel::setSourceModel(FeedRowsModel* const model)
{
    if (m_source == model) return;
    if (m_source) disconnect(m_source, nullptr, this, nullptr);
    m_source = model;
    m_deferredAdmissionCredit = 0;
    m_forceRepack = true;
    if (model) {
        connect(model, &QAbstractItemModel::rowsInserted, this,
            [this] { scheduleRelayout(); });
        connect(model, &QAbstractItemModel::rowsRemoved, this,
            [this] { scheduleRelayout(); });
        connect(model, &QAbstractItemModel::rowsMoved, this,
            [this] { scheduleRelayout(); });
        connect(model, &QAbstractItemModel::dataChanged, this,
            &MasonryWindowModel::sourceDataChanged);
        connect(model, &QAbstractItemModel::modelReset, this,
            [this] { m_forceRepack = true; scheduleRelayout(); });
        connect(model, &QObject::destroyed, this, [this] {
            m_source = nullptr;
            m_forceRepack = true;
            scheduleRelayout();
            emit sourceModelChanged();
        });
    }
    emit sourceModelChanged();
    scheduleRelayout();
}

qreal MasonryWindowModel::rowsBottom() const noexcept { return m_bottom; }

qreal MasonryWindowModel::shortestColumnBottom() const noexcept
{
    return m_shortestBottom;
}

void MasonryWindowModel::scheduleRelayout()
{
    m_sourceGeometryDirty = true;
    if (m_relayoutScheduled) return;
    m_relayoutScheduled = true;
    QTimer::singleShot(0, this, [this] {
        m_relayoutScheduled = false;
        if (m_sourceGeometryDirty)
            emit geometryInvalidated();
    });
}

void MasonryWindowModel::sourceDataChanged(const QModelIndex& first,
                                          const QModelIndex& last,
                                          const QList<int>& roles)
{
    // Revision includes viewer state AND structural hydration. Keep the
    // existing reservation only provisionally; the live card must still
    // measure its new content. Never bypass a pending structural layout.
    if (!m_source || m_sourceGeometryDirty || m_forceRepack
        || roles.size() != 1 || roles.front() != FeedRowsModel::RevisionKeyRole
        || !first.isValid() || !last.isValid()
        || first.row() < 0 || last.row() < first.row()
        || last.row() >= m_geometry.size()
        || m_source->count() != m_geometry.size()) {
        scheduleRelayout();
        return;
    }
    // Validate the entire changed range before touching any slot. A cached
    // height for a returning revision can require genuine reflow.
    for (int i = first.row(); i <= last.row(); ++i) {
        const auto& row = m_source->m_rows.at(i);
        const auto& slot = m_geometry.at(i);
        const QString id = heightKey(slot.key, row.revisionKey, m_cardWidth);
        const auto transient = m_resizeSamples.constFind(id);
        const auto measured = m_heightSamples.constFind(id);
        if (row.stableKey != slot.key
            || (transient != m_resizeSamples.cend() && *transient != slot.height)
            || (transient == m_resizeSamples.cend()
                && measured != m_heightSamples.cend() && *measured != slot.height)) {
            scheduleRelayout();
            return;
        }
    }
    for (int i = first.row(); i <= last.row(); ++i)
        m_geometry[i].revision = m_source->m_rows.at(i).revisionKey;

    // Only notify already admitted rows. Offscreen slots pick up the new
    // revision on entry, with no creation, lane changes or viewport restore.
    bool staleParkedSlot = false;
    for (int i = 0; i < m_window.size(); ++i) {
        auto& slot = m_window[i];
        if (slot.sourceIndex < first.row() || slot.sourceIndex > last.row())
            continue;
        const auto& desired = m_geometry.at(slot.sourceIndex);
        if (slot.retiring) {
            // The parked payload is intentionally frozen. A revision change
            // must invalidate its eligibility even while the reader is idle,
            // without waking its bindings or rebuilding all numeric lanes.
            staleParkedSlot |= slot.parked && slot.revision != desired.revision;
            continue;
        }
        if (slot.key != desired.key) {
            scheduleRelayout();
            return;
        }
        if (slot.revision == desired.revision)
            continue;
        slot.revision = desired.revision;
        emit dataChanged(createIndex(i, 0), createIndex(i, 0), {RevisionKeyRole});
    }
    if (staleParkedSlot)
        emit viewportInvalidated();
}

QString MasonryWindowModel::heightKey(const QString& key, const QString& revision,
                                    const qreal width) const
{
    return key + QLatin1Char('|') + revision + QLatin1Char('|')
        + QString::number(width, 'f', 2);
}

qreal MasonryWindowModel::recalledHeight(const QString& key, const QString& revision,
                                         const qreal width) const
{
    if (key.isEmpty() || !std::isfinite(width) || width <= 0) return 0;
    const QString id = heightKey(key, revision, width);
    return m_exactSamples.value(id) ? m_heightSamples.value(id) : 0;
}

qreal MasonryWindowModel::fallbackHeight(const Slot& slot) const
{
    if (slot.kind == QStringLiteral("profile")) return 72.0;
    if (slot.media == QStringLiteral("gallery")) return std::max(360.0, m_cardWidth * 1.25);
    if (slot.media == QStringLiteral("single-image")) return std::max(260.0, m_cardWidth * 1.05);
    return slot.kind == QStringLiteral("developer") ? 350.0 : 210.0;
}

void MasonryWindowModel::requestRepack() noexcept
{
    // Only an explicit presentation reset may discard admitted lane identity.
    m_forceRepack = true;
}

bool MasonryWindowModel::retainHeight(const QString& key, const QString& revision,
                                      const qreal width, const qreal height,
                                      const bool measured, const bool transient)
{
    if (key.isEmpty() || !std::isfinite(width) || !std::isfinite(height) || height <= 0
        || width <= 0) return false;
    const QString id = heightKey(key, revision, width);
    if (transient) {
        if (std::abs(m_resizeSampleWidth - width) >= 0.01) {
            if (!m_resizeSamples.isEmpty()) m_heightGeometryDirty = true;
            m_resizeSamples.clear();
            m_resizeSampleWidth = width;
        }
        const auto prior = m_resizeSamples.constFind(id);
        if (prior != m_resizeSamples.cend() && std::abs(*prior - height) < 1.0)
            return false;
        if (m_resizeSamples.size() >= 160 && prior == m_resizeSamples.cend())
            return false;
        m_resizeSamples.insert(id, height);
        m_heightGeometryDirty = true;
        return true;
    }
    const auto existing = m_heightSamples.constFind(id);
    if (existing != m_heightSamples.cend()
        && m_exactSamples.value(id) && !measured) return false;
    if (existing != m_heightSamples.cend() && std::abs(*existing - height) < 1.0) {
        if (measured) m_exactSamples[id] = true;
        return false;
    }
    if (existing == m_heightSamples.cend()) {
        m_sampleOrder.append(id);
        if (m_sampleOrder.size() > 600) {
            const QString expired = m_sampleOrder.takeFirst();
            m_heightSamples.remove(expired);
            m_exactSamples.remove(expired);
            m_heightGeometryDirty = true;
        }
    }
    m_heightSamples[id] = height;
    m_exactSamples[id] = measured;
    // A new revision needs its own cached sample even when its measured
    // geometry is unchanged. Storing that sample alone is not a reflow.
    if (!m_sourceGeometryDirty && !m_forceRepack && width == m_cardWidth) {
        const auto found = m_indexByKey.constFind(key);
        if (found != m_indexByKey.cend()) {
            const auto& slot = m_geometry.at(*found);
            if (slot.revision == revision && slot.height == height
                && !m_resizeSamples.contains(id))
                return false;
        }
    }
    m_heightGeometryDirty = true;
    return true;
}

void MasonryWindowModel::relayout(const int columns, const qreal cardWidth,
                                 const qreal gap, const qreal top,
                                 const qreal leadingInset, const bool rtl,
                                 const bool deferWindowUpdate)
{
    if (!(cardWidth > 0) || !std::isfinite(cardWidth)) return;
    const int nextColumns = std::clamp(columns, 1, 8);
    const qreal nextGap = std::max(0.0, gap);
    const qreal nextTop = std::max(0.0, top);
    const qreal nextInset = std::max(0.0, leadingInset);
    // A navigation jump can request a geometry commit without changing
    // any layout inputs. Window admission is independent of that commit.
    if (!m_sourceGeometryDirty && !m_heightGeometryDirty && !m_forceRepack
        && m_columns == nextColumns && m_cardWidth == cardWidth
        && m_gap == nextGap && m_top == nextTop && m_inset == nextInset
        && m_rtl == rtl) {
        if (!deferWindowUpdate) synchronizeWindow();
        return;
    }
    const bool packAgain = m_forceRepack || m_columns != nextColumns;
    // Keep the previous geometry and stable-key index intact until the new
    // geometry is complete. They already own both provisional heights and
    // committed lanes; rebuilding two temporary hash tables duplicates work.
    m_columns = nextColumns;
    m_cardWidth = cardWidth;
    m_gap = nextGap;
    m_top = nextTop;
    m_inset = nextInset;
    m_rtl = rtl;
    m_forceRepack = false;
    QVector<qreal> bottoms(m_columns, m_top);
    m_lanes = QVector<QVector<int>>(m_columns);
    QVector<Slot> geometry{};
    QHash<QString, int> indexByKey{};
    if (m_source) {
        geometry.reserve(m_source->count());
        indexByKey.reserve(m_source->count());
    }
    for (int index = 0; m_source && index < m_source->count(); ++index) {
        // Same feature/translation unit: read primitive roles directly.
        // Constructing a QVariantMap for every row during each relayout
        // created avoidable GUI-thread allocations in long timelines.
        const FeedRowsModel::Row& data = m_source->m_rows.at(index);
        Slot slot{};
        slot.key = data.stableKey;
        slot.revision = data.revisionKey;
        slot.kind = data.presentationKind;
        slot.media = data.mediaLayoutKind;
        indexByKey.insert(slot.key, index);
        slot.sourceIndex = index;
        const auto prior = m_indexByKey.constFind(slot.key);
        const Slot* previous = prior == m_indexByKey.cend()
            ? nullptr : &m_geometry.at(*prior);
        if (!packAgain && previous && previous->laneCommitted
            && previous->column >= 0 && previous->column < m_columns) {
            slot.column = previous->column;
            slot.laneCommitted = true;
        } else {
            slot.column = static_cast<int>(std::min_element(bottoms.cbegin(),
                                                            bottoms.cend()) - bottoms.cbegin());
        }
        const QString id = heightKey(slot.key, slot.revision, m_cardWidth);
        const auto sample = m_heightSamples.constFind(id);
        // Engagement/viewer revisions do not imply a visual-height change.
        // Hold the same cast's previous geometry until its actual delegate
        // reports a new painted height instead of flashing to a placeholder.
        const auto resizeSample = m_resizeSamples.constFind(id);
        slot.height = resizeSample != m_resizeSamples.cend() ? *resizeSample
            : sample != m_heightSamples.cend() ? *sample
            : previous ? previous->height : fallbackHeight(slot);
        slot.y = bottoms[slot.column];
        const int visualColumn = m_rtl ? m_columns - 1 - slot.column : slot.column;
        slot.x = m_inset + visualColumn * (m_cardWidth + m_gap);
        bottoms[slot.column] += slot.height + m_gap;
        m_lanes[slot.column].append(index);
        geometry.append(std::move(slot));
    }
    m_geometry = std::move(geometry);
    m_indexByKey = std::move(indexByKey);
    m_sourceGeometryDirty = false;
    m_heightGeometryDirty = false;
    m_bottom = m_geometry.isEmpty() ? std::max(0.0, m_top - m_gap)
        : *std::max_element(bottoms.cbegin(), bottoms.cend());
    m_shortestBottom = m_geometry.size() >= m_columns
        ? *std::min_element(bottoms.cbegin(), bottoms.cend())
        : std::max(0.0, m_top - m_gap);
    emit geometryChanged();
    // QML restores the stable scroll anchor before committing admissions.
    // Avoid evicting delegates against the pre-relayout viewport.
    if (!deferWindowUpdate) synchronizeWindow();
}

int MasonryWindowModel::laneAt(const qreal x) const noexcept
{
    // Cast only after bounding the floating coordinate. C++ does not define
    // a floating-to-int conversion if the result is outside int's range.
    const qreal position = (x - m_inset) / std::max(1.0, m_cardWidth + m_gap);
    int visual = 0;
    if (position >= static_cast<qreal>(m_columns - 1))
        visual = m_columns - 1;
    else if (position > 0.0)
        visual = static_cast<int>(position); // 0 < position < 7
    return m_rtl ? m_columns - visual - 1 : visual;
}

int MasonryWindowModel::indexAt(const qreal x, const qreal y) const
{
    if (m_geometry.isEmpty() || !std::isfinite(x) || !std::isfinite(y))
        return -1;
    const auto probe = [this, y](const int column) {
        const auto& lane = m_lanes.at(column);
        const auto it = std::lower_bound(lane.cbegin(), lane.cend(), y,
            [this](const int index, const qreal position) {
                const Slot& slot = m_geometry.at(index);
                return slot.y + slot.height < position;
            });
        if (it != lane.cend() && m_geometry.at(*it).y <= y)
            return *it;
        return -1;
    };
    const int nearest = probe(laneAt(x));
    if (nearest >= 0) return nearest;
    for (int lane = 0; lane < m_columns; ++lane) {
        const int index = probe(lane);
        if (index >= 0) return index;
    }
    return -1;
}

QVariantMap MasonryWindowModel::geometryAt(const int sourceIndex) const
{
    if (sourceIndex < 0 || sourceIndex >= m_geometry.size()) return {};
    const Slot& slot = m_geometry.at(sourceIndex);
    return {{QStringLiteral("x"), slot.x}, {QStringLiteral("y"), slot.y},
            {QStringLiteral("height"), slot.height}, {QStringLiteral("stableKey"), slot.key}};
}

QVariantMap MasonryWindowModel::geometryForKey(const QString& key) const
{
    const auto found = m_indexByKey.constFind(key);
    return found == m_indexByKey.cend() ? QVariantMap{} : geometryAt(*found);
}

int MasonryWindowModel::windowIndexForSource(const int sourceIndex) const
{
    for (int index = 0; index < m_window.size(); ++index)
        if (!m_window.at(index).retiring && m_window.at(index).sourceIndex == sourceIndex) return index;
    return -1;
}

bool MasonryWindowModel::setViewport(const qreal top, const qreal height,
                                    const qreal enteringBuffer,
                                    const qreal retentionBuffer, const bool active,
                                    const bool retainExisting, const int admissionBudget,
                                    const int evictionBudget, const int evictionTimeBudgetMs,
                                    const int parkedBudget)
{
    m_viewportTop = std::isfinite(top) ? top : 0.0;
    m_viewportHeight = std::max(0.0, std::isfinite(height) ? height : 0.0);
    m_buffer = std::max(0.0, std::isfinite(retentionBuffer) ? retentionBuffer : 0.0);
    m_enterBuffer = std::max(0.0, std::isfinite(enteringBuffer) ? enteringBuffer : 0.0);
    m_active = active;
    if (!active || (!retainExisting && m_retainExisting)) {
        if (!m_resizeSamples.isEmpty()) m_heightGeometryDirty = true;
        m_resizeSamples.clear();
        m_resizeSampleWidth = 0;
    }
    m_retainExisting = active && retainExisting;
    return synchronizeWindow(admissionBudget, evictionBudget, evictionTimeBudgetMs, parkedBudget);
}

double MasonryWindowModel::admissionClockMs() const noexcept
{
    return std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

void MasonryWindowModel::setRetirementProtected(const QString& key, const bool pending)
{
    if (key.isEmpty()) return;
    if (!pending) {
        m_retirementProtected.remove(key);
        return;
    }
    // Protection belongs to a live model identity, not a future admission.
    if (std::ranges::any_of(m_window, [&key](const Slot& slot) { return slot.key == key; }))
        m_retirementProtected.insert(key);
}

bool MasonryWindowModel::synchronizeWindow(const int admissionBudget, const int evictionBudget,
                                           const int evictionTimeBudgetMs, const int parkedBudget)
{
    const bool tracing = masonryWorkLog().isDebugEnabled();
    QElapsedTimer workClock;
    if (tracing) workClock.start();
    qint64 planningNs = 0, evictionNs = 0, roleNs = 0, insertNs = 0, moveNs = 0;
    const auto publishNs = [&] { return roleNs + insertNs + moveNs; };
    int removed = 0, inserted = 0;
    const auto measure = [&workClock, tracing](qint64& sum, auto&& action) {
        const auto start = tracing ? workClock.nsecsElapsed() : 0;
        action();
        if (tracing) sum += workClock.nsecsElapsed() - start;
    };
    QVector<int> admitted{};
    if (m_active && m_viewportHeight > 0) {
        const qreal minimum = m_viewportTop - m_buffer;
        const qreal maximum = m_viewportTop + m_viewportHeight + m_buffer;
        const qreal enterTop = m_viewportTop - m_enterBuffer;
        const qreal enterBottom = m_viewportTop + m_viewportHeight + m_enterBuffer;
        QHash<QString, bool> retained{};
        for (const Slot& slot : std::as_const(m_window))
            if (!slot.retiring) retained.insert(slot.key, true);
        for (const auto& lane : std::as_const(m_lanes)) {
            auto it = std::lower_bound(lane.cbegin(), lane.cend(), minimum,
                [this](const int index, const qreal position) {
                    const Slot& slot = m_geometry.at(index);
                    return slot.y + slot.height < position;
                });
            for (; it != lane.cend() && m_geometry.at(*it).y <= maximum; ++it) {
                const Slot& slot = m_geometry.at(*it);
                if ((slot.y + slot.height >= enterTop && slot.y <= enterBottom)
                    || retained.contains(slot.key)) admitted.append(*it);
            }
        }
        // During the short resize transaction retain the existing delegate
        // identities, but still admit newly visible cards. Removed source
        // rows are never retained. Normal bounded eviction resumes on settle.
        if (m_retainExisting) {
            constexpr qsizetype resizeRetentionLimit{160};
            for (const Slot& slot : std::as_const(m_window)) {
                if (admitted.size() >= resizeRetentionLimit) break;
                if (slot.retiring) continue;
                const auto found = m_indexByKey.constFind(slot.key);
                if (found != m_indexByKey.cend()
                    && std::find(admitted.cbegin(), admitted.cend(), *found) == admitted.cend())
                    admitted.append(*found);
            }
        }
        std::sort(admitted.begin(), admitted.end());
        admitted.erase(std::unique(admitted.begin(), admitted.end()), admitted.end());
    }
    // Retain existing identities and admit visible/nearest new slots first.
    // Only the selected rows reach Repeater in this transaction; geometry
    // for all source rows remains valid. Recompute on every pass so a fast
    // scroll never finishes admitting cards from an obsolete viewport.
    bool morePending = false;
    const auto distance = [this](int index) {
        const auto& slot = m_geometry.at(index);
        return std::max({qreal{0}, m_viewportTop - (slot.y + slot.height),
            slot.y - (m_viewportTop + m_viewportHeight)});
    };
    const auto nearer = [&distance](int left, int right) {
        const auto a = distance(left), b = distance(right);
        return a == b ? left < right : a < b;
    };
    if (admissionBudget > 0 && !admitted.isEmpty()) {
        QSet<QString> currentKeys;
        currentKeys.reserve(m_window.size());
        for (const auto& slot : std::as_const(m_window))
            currentKeys.insert(slot.key);
        QVector<int> selected;
        QVector<int> newcomers;
        selected.reserve(admitted.size());
        newcomers.reserve(admitted.size());
        for (const int sourceIndex : std::as_const(admitted)) {
            if (currentKeys.contains(m_geometry.at(sourceIndex).key))
                selected.append(sourceIndex);
            else
                newcomers.append(sourceIndex);
        }
        if (newcomers.size() > admissionBudget) {
            std::partial_sort(newcomers.begin(), newcomers.begin() + admissionBudget,
                newcomers.end(), nearer);
            newcomers.resize(admissionBudget);
            morePending = true;
        }
        selected.append(newcomers);
        std::sort(selected.begin(), selected.end());
        admitted = std::move(selected);
    }
    // Evict departed ranges before inserting replacements. This avoids
    // temporarily holding both entire viewport windows during fast jumps.
    // A retained stable key keeps its persistent index and delegate.
    const auto previousCount = m_window.size();
    QSet<QString> desiredKeys;
    desiredKeys.reserve(admitted.size());
    for (const int sourceIndex : std::as_const(admitted))
        desiredKeys.insert(m_geometry.at(sourceIndex).key);
    // Keep only nearby departed cards with exactly the same payload identity.
    // They remain hidden and cannot answer viewport queries. Prefer the
    // closest candidates; a distant jump or source change drains the pool.
    QSet<int> parkedIndices;
    if (m_active && parkedBudget > 0 && m_viewportHeight > 0) {
        QVector<int> candidates;
        const qreal parkDistance = m_buffer + m_viewportHeight;
        for (const auto& slot : std::as_const(m_window)) {
            if (desiredKeys.contains(slot.key) || (slot.retiring && !slot.parked))
                continue;
            const auto found = m_indexByKey.constFind(slot.key);
            if (found == m_indexByKey.cend()) continue;
            const auto& next = m_geometry.at(*found);
            if (slot.revision != next.revision || slot.kind != next.kind
                || slot.media != next.media || distance(*found) > parkDistance)
                continue;
            candidates.append(*found);
        }
        const auto limit = std::min<qsizetype>(std::clamp(parkedBudget, 0, 8), candidates.size());
        std::partial_sort(candidates.begin(), candidates.begin() + limit,
                          candidates.end(), nearer);
        for (qsizetype i = 0; i < limit; ++i) {
            const int sourceIndex = candidates.at(i);
            parkedIndices.insert(sourceIndex);
            desiredKeys.insert(m_geometry.at(sourceIndex).key);
            admitted.append(sourceIndex);
        }
        std::sort(admitted.begin(), admitted.end());
    }
    const auto desiredSlot = [&](const int sourceIndex) {
        auto& geometry = m_geometry[sourceIndex];
        geometry.laneCommitted = true;
        Slot next = geometry;
        next.parked = parkedIndices.contains(sourceIndex);
        next.retiring = next.parked;
        return next;
    };
    if (tracing) planningNs = workClock.nsecsElapsed();
    // Remove no more than the requested number. A disjoint jump or a
    // filter clear can otherwise synchronously destroy dozens of rich cards.
    // Unremoved departed slots remain in their old position, marked retiring;
    // they cannot paint, receive input or be returned by index lookup.
    const bool pacedEviction = evictionTimeBudgetMs > 0;
    const auto hasNewcomer = [&] {
        QSet<QString> present;
        present.reserve(m_window.size());
        for (const auto& slot : std::as_const(m_window)) present.insert(slot.key);
        return std::ranges::any_of(admitted, [&](const int i) {
            return !present.contains(m_geometry.at(i).key);
        });
    };
    if (!pacedEviction || !m_active || (m_deferredAdmissionCredit > 0 && !hasNewcomer()))
        m_deferredAdmissionCredit = 0;
    const bool admissionOnly = m_deferredAdmissionCredit > 0;
    QElapsedTimer evictionClock;
    if (pacedEviction) evictionClock.start();
    const qint64 deadlineNs = static_cast<qint64>(evictionTimeBudgetMs) * 1'000'000;
    if (!admissionOnly)
        removed = genycaster::ui::detail::evictDepartedRanges(
        static_cast<int>(m_window.size()), evictionBudget,
        [&](int index) {
            const auto& key = m_window.at(index).key;
            return desiredKeys.contains(key) || m_retirementProtected.contains(key);
        },
        [&](int first, int last) {
            measure(evictionNs, [&] {
                beginRemoveRows({}, first, last);
                m_window.remove(first, last - first + 1);
                endRemoveRows();
            });
        }, pacedEviction ? 1 : 0, [&] {
            return pacedEviction && evictionClock.nsecsElapsed() >= deadlineNs;
        });
    // A 6–10 ms destruction followed by a rich insertion can consume the
    // entire 60 Hz budget. Do not compound a retirement that exhausted the
    // soft deadline. Reserve freed positions for the next admission-only
    // turn, so forward progress cannot starve behind a retirement backlog.
    const bool admissionThrottled = pacedEviction && removed > 0
        && evictionClock.nsecsElapsed() >= deadlineNs;
    if (admissionThrottled && m_active && hasNewcomer())
        m_deferredAdmissionCredit = removed;
    if (admissionThrottled || admissionOnly) {
        QSet<QString> present;
        present.reserve(m_window.size());
        for (const auto& slot : std::as_const(m_window)) present.insert(slot.key);
        int nearest = -1;
        for (const int sourceIndex : std::as_const(admitted)) {
            if (!present.contains(m_geometry.at(sourceIndex).key)
                && (nearest < 0 || nearer(sourceIndex, nearest)))
                nearest = sourceIndex;
        }
        const auto previousSize = admitted.size();
        admitted.erase(std::remove_if(admitted.begin(), admitted.end(),
            [&](const int sourceIndex) {
                return (admissionThrottled || sourceIndex != nearest)
                    && !present.contains(m_geometry.at(sourceIndex).key);
            }), admitted.end());
        morePending = morePending || admitted.size() != previousSize;
    }
    bool evictionPending = false;
    for (const auto& slot : std::as_const(m_window)) {
        if (!desiredKeys.contains(slot.key)) {
            evictionPending = true;
            break;
        }
    }
    if (evictionPending) {
        // While draining, keep physical model order. Avoid moves of items
        // that are about to disappear; still refresh retained geometry and
        // admit newly visible slots without waiting for the entire drain.
        QSet<QString> present;
        present.reserve(m_window.size());
        // Publish contiguous retirement flags as a range, rather than
        // waking every observer independently. Preserve exact changed rows.
        int firstRetiring = -1;
        const auto flushRetiring = [&](const int last) {
            if (firstRetiring < 0) return;
            measure(roleNs, [&] {
                emit dataChanged(createIndex(firstRetiring, 0), createIndex(last, 0), {RetiringRole, ParkedRole});
            });
            firstRetiring = -1;
        };
        for (int i = 0; i < m_window.size(); ++i) {
            const auto& current = m_window.at(i);
            present.insert(current.key);
            if (!desiredKeys.contains(current.key) && (!current.retiring || current.parked)) {
                m_window[i].retiring = true;
                m_window[i].parked = false;
                if (firstRetiring < 0) firstRetiring = i;
                continue;
            }
            flushRetiring(i - 1);
            if (!desiredKeys.contains(current.key)) continue;
            const auto source = m_indexByKey.constFind(current.key);
            if (source != m_indexByKey.cend()) {
                measure(roleNs, [&] { updateWindowSlot(i, desiredSlot(*source)); });
            }
        }
        flushRetiring(count() - 1);
        QVector<int> entering;
        // Do not grow the transient working set during a retirement backlog.
        for (const int sourceIndex : std::as_const(admitted)) {
            if (!present.contains(m_geometry.at(sourceIndex).key))
                entering.append(sourceIndex);
        }
        // If the time budget freed fewer slots than the admission budget,
        // use those positions for the closest cards, not earliest source IDs.
        const int allowance = admissionOnly ? m_deferredAdmissionCredit : removed;
        if (entering.size() > allowance) {
            std::partial_sort(entering.begin(), entering.begin() + allowance,
                entering.end(), nearer);
            entering.resize(allowance);
        }
        std::sort(entering.begin(), entering.end());
        if (!entering.isEmpty()) {
            const int first = static_cast<int>(m_window.size());
            measure(insertNs, [&] {
                beginInsertRows({}, first, first + static_cast<int>(entering.size()) - 1);
                for (const int sourceIndex : std::as_const(entering)) {
                    auto& desired = m_geometry[sourceIndex];
                    desired.laneCommitted = true;
                    m_window.append(desired);
                }
                endInsertRows();
            });
            inserted += static_cast<int>(entering.size());
        }
        if (admissionOnly)
            m_deferredAdmissionCredit = std::max(0, m_deferredAdmissionCredit - inserted);
        if (previousCount != m_window.size()) emit countChanged();
        if (tracing && workClock.elapsed() >= 8)
            qCDebug(masonryWorkLog) << "window" << "planningMs" << static_cast<double>(planningNs) / 1e6
                << "evictionMs" << static_cast<double>(evictionNs) / 1e6 << "publishMs" << static_cast<double>(publishNs()) / 1e6
                << "roleMs" << static_cast<double>(roleNs) / 1e6
                << "insertMs" << static_cast<double>(insertNs) / 1e6
                << "moveMs" << static_cast<double>(moveNs) / 1e6
                << "removed" << removed << "inserted" << inserted
                << "admissionThrottled" << admissionThrottled
                << "admissionOnly" << admissionOnly
                << "retirementPending" << true << "slots" << m_window.size();
        return true;
    }
    QSet<QString> existingKeys;
    existingKeys.reserve(m_window.size());
    for (const auto& slot : std::as_const(m_window))
        existingKeys.insert(slot.key);
    int index = 0;
    while (index < admitted.size()) {
        const int sourceIndex = admitted.at(index);
        // Once admitted, a cast keeps its lane across hydration, eviction,
        // reverse scrolling and engagement revisions. Unseen rows can still
        // fill the shorter lane as real heights replace initial estimates.
        const Slot desired = desiredSlot(sourceIndex);
        if (index >= m_window.size() || m_window.at(index).key != desired.key) {
            int found = -1;
            if (existingKeys.contains(desired.key)) {
                for (int search = index + 1; search < m_window.size(); ++search) {
                    if (m_window.at(search).key == desired.key) {
                        found = search;
                        break;
                    }
                }
            }
            if (found >= 0) {
                measure(moveNs, [&] {
                    if (beginMoveRows({}, found, found, {}, index)) {
                        m_window.move(found, index);
                        endMoveRows();
                    }
                });
            } else {
                // Batch consecutive new identities into one model signal.
                // QML still receives the exact roles and order for every row.
                int end = index;
                while (end + 1 < admitted.size()
                       && !existingKeys.contains(m_geometry.at(admitted.at(end + 1)).key))
                    ++end;
                measure(insertNs, [&] {
                    beginInsertRows({}, index, end);
                    m_window.insert(index, end - index + 1, Slot{});
                    for (int i = index; i <= end; ++i) {
                        m_window[i] = desiredSlot(admitted.at(i));
                    }
                    endInsertRows();
                });
                inserted += end - index + 1;
                index = end + 1;
                continue;
            }
        }
        measure(roleNs, [&] { updateWindowSlot(index, desired); });
        ++index;
    }
    if (index < m_window.size()) {
        measure(evictionNs, [&] {
            beginRemoveRows({}, index, count() - 1);
            m_window.resize(index);
            endRemoveRows();
        });
    }
    if (admissionOnly)
        m_deferredAdmissionCredit = morePending
            ? std::max(0, m_deferredAdmissionCredit - inserted) : 0;
    if (previousCount != m_window.size())
        emit countChanged();
    if (tracing && workClock.elapsed() >= 8)
        qCDebug(masonryWorkLog) << "window" << "planningMs" << static_cast<double>(planningNs) / 1e6
            << "evictionMs" << static_cast<double>(evictionNs) / 1e6 << "publishMs" << static_cast<double>(publishNs()) / 1e6
            << "roleMs" << static_cast<double>(roleNs) / 1e6
            << "insertMs" << static_cast<double>(insertNs) / 1e6
            << "moveMs" << static_cast<double>(moveNs) / 1e6
            << "removed" << removed << "inserted" << inserted
            << "admissionThrottled" << admissionThrottled
            << "admissionOnly" << admissionOnly
            << "retirementPending" << false << "slots" << m_window.size();
    return morePending;
}

void MasonryWindowModel::updateWindowSlot(const int index, const Slot& desired)
{
    Slot& current = m_window[index];
    QList<int> changedRoles{};
    if (current.sourceIndex != desired.sourceIndex) {
        changedRoles.append(SourceIndexRole);
    }
    if (current.revision != desired.revision) {
        changedRoles.append(RevisionKeyRole);
    }
    if (current.kind != desired.kind) {
        changedRoles.append(PresentationKindRole);
    }
    if (current.media != desired.media) {
        changedRoles.append(MediaLayoutKindRole);
    }
    if (std::abs(current.x - desired.x) >= 0.5) {
        changedRoles.append(CardXRole);
    }
    if (std::abs(current.y - desired.y) >= 0.5) {
        changedRoles.append(CardYRole);
    }
    if (std::abs(current.height - desired.height) >= 0.5) {
        changedRoles.append(CardHeightRole);
    }
    if (current.retiring != desired.retiring)
        changedRoles.append(RetiringRole);
    if (current.parked != desired.parked)
        changedRoles.append(ParkedRole);
    if (!changedRoles.isEmpty()) {
        current = desired;
        // Geometry corrections must not invalidate unchanged cast payloads
        // and rebuild their rich text/media bindings on the GUI thread.
        emit dataChanged(createIndex(index, 0), createIndex(index, 0), changedRoles);
    }

}
