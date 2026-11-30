/*!
 * @file        ui/app/identity/connections.hpp
 * @brief       Linked account connections controller.
 *
 * @details
 * Displays server-verified linked identity records without storing
 * provider credentials or treating a catalog entry as proof of a
 * connection.
 *
 * @author      Kambiz Asadzadeh
 * @since       21 Oct 2026
 * @copyright   Copyright (c) 2026 Genyleap.
 * @license     See LICENSE in repository root (GPL-3.0-only).
 */

#pragma once

#include <QByteArray>
#include <QNetworkAccessManager>
#include <QPointer>
#include <QNetworkReply>
#include <QTimer>
#include <QSet>
#include <QVariantList>
#include <QtTypes>
#include <cstdint>
#include <functional>
#include <optional>
#include <memory>
#if defined(Q_OS_ANDROID) && defined(GENYCASTER_ANDROID_FCM)
#include "../platform/push/android_push_bridge.hpp"
#define GENYCASTER_NATIVE_PUSH 1
namespace genycaster::push { using NativePushBridge = AndroidPushBridge; }
#elif defined(GENYCASTER_DESKTOP_SESSION_PUSH)
#include "../platform/push/desktop_session_bridge.hpp"
#define GENYCASTER_NATIVE_PUSH 1
namespace genycaster::push { using NativePushBridge = DesktopSessionBridge; }
#elif defined(Q_OS_DARWIN) && defined(GENYCASTER_APPLE_PUSH)
#include "../platform/push/apple_push_bridge.hpp"
#define GENYCASTER_NATIVE_PUSH 1
namespace genycaster::push { using NativePushBridge = ApplePushBridge; }
#elif defined(Q_OS_WIN) && defined(GENYCASTER_WINDOWS_PUSH)
#include "../platform/push/windows_push_bridge.hpp"
#define GENYCASTER_NATIVE_PUSH 1
namespace genycaster::push { using NativePushBridge = WindowsPushBridge; }
#endif

#include "browser_auth.hpp"
#include <QObject>
class QSettings;
class QNetworkRequest;
class QJsonObject;
#include <QString>
#include <QStringList>
#include <QUrl>

/** @brief Qt presentation adapter for OpenProof connections. OpenProof remains
 * the only authority for linked identities. Transient account-scoped bearer
 * stays in native C++ memory, never in QML/JS, storage or browser URL. */
class OpenProofConnectionsController final : public QObject {
    Q_OBJECT
    Q_PROPERTY(QStringList providers READ providers NOTIFY stateChanged)
    Q_PROPERTY(bool loading READ loading NOTIFY stateChanged)
    Q_PROPERTY(bool catalogFallback READ catalogFallback NOTIFY stateChanged)
    Q_PROPERTY(QString error READ error NOTIFY stateChanged)
    Q_PROPERTY(QString identityIssuer READ identityIssuer CONSTANT)
    Q_PROPERTY(bool authorized READ authorized NOTIFY stateChanged)
    Q_PROPERTY(QString nativeEnrollmentPhase READ nativeEnrollmentPhase NOTIFY stateChanged)
    Q_PROPERTY(bool authorizing READ authorizing NOTIFY stateChanged)
    Q_PROPERTY(QString approvalUrl READ approvalUrl NOTIFY stateChanged)
    Q_PROPERTY(QVariantList connections READ connections NOTIFY stateChanged)
    Q_PROPERTY(bool actionBusy READ actionBusy NOTIFY stateChanged)
    Q_PROPERTY(bool cachedSnapshot READ cachedSnapshot NOTIFY stateChanged)
    Q_PROPERTY(QString pendingProvider READ pendingProvider NOTIFY stateChanged)
    Q_PROPERTY(QString manualLinkedInUrl READ manualLinkedInUrl NOTIFY stateChanged)
    Q_PROPERTY(bool cloudBusy READ cloudBusy NOTIFY cloudStateChanged)
    Q_PROPERTY(QVariantMap pushPreferences READ pushPreferences NOTIFY pushPreferencesChanged)
    Q_PROPERTY(bool cloudAuthorizationReady READ cloudAuthorizationReady NOTIFY stateChanged)
    Q_PROPERTY(QString stickerPreviewBaseUrl READ stickerPreviewBaseUrl CONSTANT)
    Q_PROPERTY(bool cloudSessionBusy READ cloudSessionBusy NOTIFY stateChanged)
    Q_PROPERTY(bool accountProofBusy READ accountProofBusy NOTIFY stateChanged)
    Q_PROPERTY(QString accountProofError READ accountProofError NOTIFY stateChanged)
    Q_PROPERTY(qulonglong activeAccountFid READ activeAccountFid NOTIFY stateChanged)
    Q_PROPERTY(bool cloudServiceAvailable READ cloudServiceAvailable NOTIFY cloudStateChanged)
    Q_PROPERTY(QString cloudError READ cloudError NOTIFY cloudStateChanged)
    Q_PROPERTY(int cloudRevision READ cloudRevision NOTIFY cloudStateChanged)
    Q_PROPERTY(QVariantMap cloudProfileExtras READ cloudProfileExtras NOTIFY cloudStateChanged)
    Q_PROPERTY(QVariantMap feedbackStats READ feedbackStats NOTIFY feedbackChanged)
    Q_PROPERTY(QVariantList feedbackReports READ feedbackReports NOTIFY feedbackChanged)
    Q_PROPERTY(QString feedbackError READ feedbackError NOTIFY feedbackChanged)
    Q_PROPERTY(bool feedbackBusy READ feedbackBusy NOTIFY feedbackChanged)
    Q_PROPERTY(bool feedbackSubmitted READ feedbackSubmitted NOTIFY feedbackChanged)
    Q_PROPERTY(QVariantMap profileStatus READ profileStatus NOTIFY profileStatusChanged)
    Q_PROPERTY(QString profileStatusNetwork READ profileStatusNetwork NOTIFY profileStatusChanged)
    Q_PROPERTY(QVariantMap publicProfileExtras READ publicProfileExtras NOTIFY publicProfileExtrasChanged)
    Q_PROPERTY(QString publicProfileExtrasFid READ publicProfileExtrasFid NOTIFY publicProfileExtrasChanged)
    Q_PROPERTY(QString publicProfileExtrasNetwork READ publicProfileExtrasNetwork NOTIFY publicProfileExtrasChanged)
    Q_PROPERTY(bool publicProfileExtrasBusy READ publicProfileExtrasBusy NOTIFY publicProfileExtrasChanged)
    Q_PROPERTY(QVariantMap streak READ streak NOTIFY streakChanged)
    Q_PROPERTY(QVariantMap proPlan READ proPlan NOTIFY proPlanChanged)
    Q_PROPERTY(bool proPlanBusy READ proPlanBusy NOTIFY proPlanChanged)
    Q_PROPERTY(QString proPlanError READ proPlanError NOTIFY proPlanChanged)
    Q_PROPERTY(QVariantMap proEntitlements READ proEntitlements NOTIFY proEntitlementsChanged)
    Q_PROPERTY(bool proEntitlementsBusy READ proEntitlementsBusy NOTIFY proEntitlementsChanged)
    Q_PROPERTY(QVariantMap proPaymentQuote READ proPaymentQuote NOTIFY proBillingChanged)
    Q_PROPERTY(bool proBillingBusy READ proBillingBusy NOTIFY proBillingChanged)
    Q_PROPERTY(QString proBillingError READ proBillingError NOTIFY proBillingChanged)
    Q_PROPERTY(bool proWalletBusy READ proWalletBusy NOTIFY proWalletChanged)
    Q_PROPERTY(bool proWalletVerified READ proWalletVerified NOTIFY proWalletChanged)
    Q_PROPERTY(QString proWalletError READ proWalletError NOTIFY proWalletChanged)
    Q_PROPERTY(QVariantMap genyAssets READ genyAssets NOTIFY genyAssetsChanged)
    Q_PROPERTY(bool streakBusy READ streakBusy NOTIFY streakChanged)
    Q_PROPERTY(QString streakError READ streakError NOTIFY streakChanged)
    Q_PROPERTY(QVariantMap streakPreferences READ streakPreferences NOTIFY streakChanged)
    Q_PROPERTY(QStringList stickerPackIds READ stickerPackIds NOTIFY stickerPacksChanged)
    Q_PROPERTY(bool stickerPacksReady READ stickerPacksReady NOTIFY stickerPacksChanged)
    Q_PROPERTY(bool stickerPacksBusy READ stickerPacksBusy NOTIFY stickerPacksChanged)
    Q_PROPERTY(QString stickerPacksError READ stickerPacksError NOTIFY stickerPacksChanged)
    Q_PROPERTY(QStringList mutedProfileFids READ mutedProfileFids NOTIFY mutedProfilesChanged)
    Q_PROPERTY(bool mutedProfilesReady READ mutedProfilesReady NOTIFY mutedProfilesChanged)
    Q_PROPERTY(bool mutedProfilesBusy READ mutedProfilesBusy NOTIFY mutedProfilesChanged)
    Q_PROPERTY(QString mutedProfilesError READ mutedProfilesError NOTIFY mutedProfilesChanged)
    Q_PROPERTY(QVariantMap genyBuzzPreferences READ genyBuzzPreferences NOTIFY genyBuzzChanged)
    Q_PROPERTY(bool genyBuzzPreferencesReady READ genyBuzzPreferencesReady NOTIFY genyBuzzChanged)
    Q_PROPERTY(QVariantList genyBuzzInbox READ genyBuzzInbox NOTIFY genyBuzzChanged)
    Q_PROPERTY(bool genyBuzzBusy READ genyBuzzBusy NOTIFY genyBuzzChanged)
    Q_PROPERTY(QString genyBuzzError READ genyBuzzError NOTIFY genyBuzzChanged)
    Q_PROPERTY(qulonglong genyBuzzLastSentFid READ genyBuzzLastSentFid NOTIFY genyBuzzChanged)
    Q_PROPERTY(QVariantList streakLeaderboard READ streakLeaderboard NOTIFY streakChanged)
    Q_PROPERTY(QString publicActivitySource READ publicActivitySource NOTIFY streakChanged)
    Q_PROPERTY(QString publicActivityGithubLogin READ publicActivityGithubLogin NOTIFY streakChanged)
    Q_PROPERTY(qulonglong publicActivityFid READ publicActivityFid NOTIFY streakChanged)
    Q_PROPERTY(bool streakLeaderboardBusy READ streakLeaderboardBusy NOTIFY streakChanged)
    Q_PROPERTY(bool profileStatusBusy READ profileStatusBusy NOTIFY profileStatusChanged)
    Q_PROPERTY(QString profileStatusError READ profileStatusError NOTIFY profileStatusChanged)
    Q_PROPERTY(bool bookmarkRefreshBusy READ bookmarkRefreshBusy NOTIFY cloudStateChanged)
    Q_PROPERTY(QString bookmarkError READ bookmarkError NOTIFY cloudStateChanged)
    Q_PROPERTY(int bookmarkPendingCount READ bookmarkPendingCount NOTIFY cloudStateChanged)
    Q_PROPERTY(QVariantList topicCatalog READ topicCatalog NOTIFY topicsChanged)
    Q_PROPERTY(bool topicsBusy READ topicsBusy NOTIFY topicsChanged)
    Q_PROPERTY(QString topicsError READ topicsError NOTIFY topicsChanged)
    Q_PROPERTY(QVariantList topicCastItems READ topicCastItems NOTIFY topicCastsChanged)
    Q_PROPERTY(bool topicCastsBusy READ topicCastsBusy NOTIFY topicCastsChanged)
    Q_PROPERTY(bool topicCastsHasMore READ topicCastsHasMore NOTIFY topicCastsChanged)
    Q_PROPERTY(QString topicCastsError READ topicCastsError NOTIFY topicCastsChanged)
    Q_PROPERTY(QString activeCastTopic READ activeCastTopic NOTIFY topicCastsChanged)
    Q_PROPERTY(QVariantList bookmarkCollections READ bookmarkCollections NOTIFY bookmarkCollectionsChanged)
    Q_PROPERTY(QVariantList bookmarkCollectionItems READ bookmarkCollectionItems NOTIFY bookmarkCollectionsChanged)
    Q_PROPERTY(QVariantList bookmarkMembershipItems READ bookmarkMembershipItems NOTIFY bookmarkCollectionsChanged)
    Q_PROPERTY(QString activeBookmarkCollection READ activeBookmarkCollection NOTIFY bookmarkCollectionsChanged)
    Q_PROPERTY(bool bookmarkCollectionsBusy READ bookmarkCollectionsBusy NOTIFY bookmarkCollectionsChanged)
    Q_PROPERTY(QString bookmarkCollectionsError READ bookmarkCollectionsError NOTIFY bookmarkCollectionsChanged)
public:
    explicit OpenProofConnectionsController(QObject* parent = nullptr,
                                            QSettings* settings = nullptr);

    [[nodiscard]] QStringList providers() const;
    [[nodiscard]] bool loading() const noexcept;
    [[nodiscard]] bool catalogFallback() const noexcept;
    [[nodiscard]] QString error() const;
    [[nodiscard]] QString identityIssuer() const;

    /** @brief Configured browser gateway origin for a one-shot recovery proof.
     * Returns empty on invalid/non-HTTPS configuration. No bearer is exposed. */
    [[nodiscard]] QString recoveryGatewayOrigin() const;
    [[nodiscard]] bool authorized() const noexcept;

    /** Presentation-only status for an independently verified native
     * Farcaster-to-OPP enrollment. It is never account authorization. */
    [[nodiscard]] QString nativeEnrollmentPhase() const { return m_nativeEnrollmentPhase; }

    /** Trigger retry without repeating the confirmed on-chain registration. */
    Q_INVOKABLE void retryNativeEnrollment();

    /** Update only the current FID; no token, proof or subject enters QML. */
    void setNativeEnrollmentPhase(qulonglong fid, QString phase);
    [[nodiscard]] bool authorizing() const noexcept;
    [[nodiscard]] QString approvalUrl() const;
    [[nodiscard]] QVariantList connections() const;
    [[nodiscard]] bool actionBusy() const noexcept;
    [[nodiscard]] bool cachedSnapshot() const noexcept;
    [[nodiscard]] QString pendingProvider() const;
    [[nodiscard]] QString manualLinkedInUrl() const;
    [[nodiscard]] QVariantMap pushPreferences() const;
    Q_INVOKABLE void refreshPushPreferences();
    Q_INVOKABLE void retryPushPreferences();
    Q_INVOKABLE void setPushEnabled(bool enabled);
    Q_INVOKABLE void setPushKinds(const QStringList& kinds);
    Q_INVOKABLE void setPushSource(const QString& source);
    Q_INVOKABLE void setPushPreview(bool enabled);
    [[nodiscard]] bool cloudBusy() const noexcept { return m_cloudRequest != nullptr; }
    [[nodiscard]] bool cloudAuthorizationReady() const noexcept {
        return (m_verified && !m_accountBearer.isEmpty()) || m_cloudSessionVerified;
    }

    /** Public, pinned image preview endpoint. Never exposes account bearer. */
    [[nodiscard]] QString stickerPreviewBaseUrl() const;
    [[nodiscard]] bool cloudSessionBusy() const noexcept {
        return m_sessionRequest != nullptr;
    }
    [[nodiscard]] bool accountProofBusy() const noexcept {
        return m_accountProofRequest != nullptr || m_accountProofSigning;
    }
    [[nodiscard]] QString accountProofError() const { return m_accountProofError; }

    struct AccountSignerProof final {
        QString publicKeyHex;
        QString signatureHex;
        // Optional, one-ceremony native continuation. The challenge reply
        // owns it; cancellation/timeout destroys it without signing.
        std::function<std::optional<QString>(const QString& nonce)> completeDeviceProof{};
        bool authorizationDenied{false};
    };
    using AccountProofSigner = std::function<std::optional<AccountSignerProof>(
        qulonglong fid, const QString& nonce)>;

    /** @brief Local, OS-vault-backed account proof. Never exposes private keys. */
    void setAccountProofSigner(AccountProofSigner signer);
    using CloudDeviceSigner = std::function<std::optional<AccountSignerProof>(
        qulonglong, const QString& network, bool enroll, const QString& publicKey, const QString& nonce)>;
    using CloudCustodyPermit = std::function<std::optional<QString>(const QString&, const QString&)>;
    void setCloudDeviceSigner(CloudDeviceSigner signer);
    using CloudDeviceRetirer=std::function<void()>;
    void setCloudDeviceRetirer(CloudDeviceRetirer retire);
    void enrollNativeCloudDevice(qulonglong fid, QString custody, CloudCustodyPermit permit);
    [[nodiscard]] bool cloudServiceAvailable() const noexcept { return m_cloudServiceAvailable; }
    [[nodiscard]] qulonglong activeAccountFid() const noexcept { return m_viewerFid; }

    /** Account-owned GitHub activity is fetched through the existing verified
     * account network session; public unauthenticated requests cannot satisfy
     * the server's linked-identity check. No bearer is exposed to QML. */
    [[nodiscard]] QNetworkReply* requestVerifiedGitHubCalendar(
        const QString& login, int year);
    Q_INVOKABLE void checkCloudService();
    [[nodiscard]] QString cloudError() const { return m_cloudError; }
    [[nodiscard]] int cloudRevision() const noexcept { return m_cloudRevision; }
    [[nodiscard]] QVariantMap cloudProfileExtras() const { return m_cloudProfileExtras; }
    [[nodiscard]] QVariantMap feedbackStats() const { return m_feedbackStats; }
    [[nodiscard]] QVariantList feedbackReports() const { return m_feedbackReports; }
    [[nodiscard]] QString feedbackError() const { return m_feedbackError; }
    [[nodiscard]] bool feedbackBusy() const noexcept { return m_feedbackRead || m_feedbackWrite; }
    [[nodiscard]] bool feedbackSubmitted() const noexcept { return m_feedbackSubmitted; }

    /** Fetch account-owned review status and points from Genycaster. */
    Q_INVOKABLE void fetchFeedback();

    /** Submit a bounded report for the verified account, never caller-supplied FID. */
    Q_INVOKABLE void submitFeedback(const QString& category, int sentiment,
                                   const QString& message, const QString& route);
    [[nodiscard]] QVariantMap profileStatus() const { return m_profileStatus; }
    [[nodiscard]] QString profileStatusNetwork() const { return m_profileStatusNetwork; }
    [[nodiscard]] QVariantMap publicProfileExtras() const { return m_publicProfileExtras; }
    [[nodiscard]] QString publicProfileExtrasFid() const { return m_publicProfileExtrasFid; }
    [[nodiscard]] QString publicProfileExtrasNetwork() const { return m_publicProfileExtrasNetwork; }
    [[nodiscard]] bool publicProfileExtrasBusy() const noexcept {
        return m_publicProfileExtrasRead != nullptr;
    }
    Q_INVOKABLE void fetchPublicProfileExtras(const QString& fid, const QString& network);
    [[nodiscard]] QVariantMap streak() const { return m_streak; }
    [[nodiscard]] bool streakBusy() const noexcept { return m_streakRead || m_streakWrite; }
    [[nodiscard]] QString streakError() const { return m_streakError; }
    Q_INVOKABLE void fetchStreak();

    /** Explicit retry after a protocol Signer becomes ready; keeps this
     * cloud identity distinct from OpenProof social connections. */
    Q_INVOKABLE void retryAccountSession();
    Q_INVOKABLE void retryAccountSessionFromUser();
    void revalidateAccountSession();
    [[nodiscard]] QVariantMap proEntitlements() const {
        return m_proEntitlementsFid == m_viewerFid && m_viewerFid != 0
            ? m_proEntitlements : QVariantMap{};
    }
    [[nodiscard]] bool proEntitlementsBusy() const noexcept {
        return m_proEntitlementsRead != nullptr;
    }

    /** @brief Public server-owned USD price, independent of account identity. */
    [[nodiscard]] QVariantMap proPlan() const { return m_proPlan; }
    [[nodiscard]] bool proPlanBusy() const noexcept { return m_proPlanRequest != nullptr; }
    [[nodiscard]] QString proPlanError() const { return m_proPlanError; }
    Q_INVOKABLE void fetchProPlan(bool force = false);
    Q_INVOKABLE void fetchProEntitlements(bool force = false);

    /** @brief Checkout snapshot belongs to the current verified account only. */
    [[nodiscard]] QVariantMap proPaymentQuote() const {
        return m_proQuoteFid == m_viewerFid ? m_proQuote : QVariantMap{};
    }
    [[nodiscard]] bool proBillingBusy() const noexcept { return m_proBillingRequest != nullptr; }
    [[nodiscard]] QString proBillingError() const { return m_proBillingError; }
    [[nodiscard]] bool proWalletBusy() const noexcept { return m_proWalletRequest != nullptr; }
    [[nodiscard]] bool proWalletVerified() const noexcept { return m_proWalletVerified; }
    [[nodiscard]] QString proWalletError() const { return m_proWalletError; }
    Q_INVOKABLE void requestProWalletChallenge(const QString& payer);
    Q_INVOKABLE void confirmProWalletSignature(const QString& challengeId,
                                                const QString& signature);

    /** @brief Obtain a signed-account, time-limited USD-priced GENY quote. */
    Q_INVOKABLE void requestProPaymentQuote(const QString& asset = QStringLiteral("GENY"));

    /** @brief Verify an external-wallet Base transaction; never signs locally. */
    Q_INVOKABLE void verifyProPayment(const QString& transactionHash);

    /** @brief Verify an immutable quote-to-transaction binding from trusted checkout. */
    void verifyProPaymentForQuote(const QString& quoteId, const QString& transactionHash);

    /** @brief Recover the existing account session, then refresh server Pro.
     * Never provisions a signer, prompts custody, or grants a local Pro tier. */
    Q_INVOKABLE void retryProEntitlements();
    Q_INVOKABLE void retryProEntitlementsFromUser();
    [[nodiscard]] QVariantMap genyAssets() const {
        return m_genyAssetsFid == m_viewerFid && m_viewerFid != 0
            ? m_genyAssets : QVariantMap{};
    }
    Q_INVOKABLE void fetchGenyAssets(bool force = false);
    Q_INVOKABLE void recordStreakCast(const QString& hash);
    [[nodiscard]] QVariantMap streakPreferences() const { return m_streakPreferences; }
    [[nodiscard]] QStringList stickerPackIds() const { return m_stickerPackIds; }
    [[nodiscard]] bool stickerPacksReady() const noexcept { return m_stickerPacksLoaded; }
    [[nodiscard]] bool stickerPacksBusy() const noexcept { return m_stickerPacksRead || m_stickerPacksWrite; }
    [[nodiscard]] QString stickerPacksError() const { return m_stickerPacksError; }
    Q_INVOKABLE void fetchStickerPacks();
    Q_INVOKABLE void setStickerPackInstalled(const QString& id,bool installed);
    [[nodiscard]] QStringList mutedProfileFids() const { return m_mutedProfileFids; }
    [[nodiscard]] bool mutedProfilesReady() const noexcept { return m_mutedProfilesLoaded; }
    [[nodiscard]] bool mutedProfilesBusy() const noexcept { return m_mutedProfilesWrite != nullptr; }
    [[nodiscard]] QString mutedProfilesError() const { return m_mutedProfilesError; }
    Q_INVOKABLE void fetchMutedProfiles();
    Q_INVOKABLE void setProfileMuted(qulonglong targetFid, bool muted);
    // Product-owned nudge extension. 'dm' is a future entry context, NOT
    // a protocol send or a requirement for a message transport.
    [[nodiscard]] QVariantMap genyBuzzPreferences() const { return m_buzzPreferences; }
    [[nodiscard]] bool genyBuzzPreferencesReady() const noexcept { return m_buzzPreferencesReady; }
    [[nodiscard]] QVariantList genyBuzzInbox() const { return m_buzzInbox; }
    [[nodiscard]] bool genyBuzzBusy() const noexcept { return m_buzzSend || m_buzzPreferenceWrite; }
    [[nodiscard]] QString genyBuzzError() const { return m_buzzError; }
    [[nodiscard]] qulonglong genyBuzzLastSentFid() const noexcept { return m_buzzLastSentFid; }
    Q_INVOKABLE void fetchGenyBuzzPreferences();
    Q_INVOKABLE void setGenyBuzzEnabled(bool enabled);
    Q_INVOKABLE void sendGenyBuzz(qulonglong targetFid, const QString& targetKind,
                                  const QString& context = QStringLiteral("profile"));
    Q_INVOKABLE void fetchGenyBuzzInbox();
    Q_INVOKABLE void acknowledgeGenyBuzz(const QString& id);
    [[nodiscard]] QVariantList streakLeaderboard() const { return m_streakLeaderboard; }
    [[nodiscard]] bool streakLeaderboardBusy() const noexcept { return m_streakLeaderboardRead != nullptr; }
    [[nodiscard]] QString publicActivitySource() const { return m_publicActivitySource; }
    [[nodiscard]] QString publicActivityGithubLogin() const { return m_publicActivityGithubLogin; }
    [[nodiscard]] qulonglong publicActivityFid() const noexcept { return m_publicActivityFid; }
    Q_INVOKABLE void fetchPublicActivitySource(qulonglong fid);
    Q_INVOKABLE void fetchStreakPreferences();
    Q_INVOKABLE void setStreakPreferences(const QString& activitySource,
                                        bool leaderboardVisible);
    Q_INVOKABLE void fetchStreakLeaderboard(const QString& track);
    [[nodiscard]] bool profileStatusBusy() const noexcept {
        return m_profileStatusRead || m_profileStatusWrite;
    }
    [[nodiscard]] QString profileStatusError() const { return m_profileStatusError; }
    [[nodiscard]] bool bookmarkPreviewSupported() const noexcept {
        return m_bookmarkPreviewsReady;
    }
    void publishBookmarkPreviewIfMissing(const QString& castId,
                                         const QVariantMap& snapshot);
    [[nodiscard]] bool bookmarkRefreshBusy() const noexcept {
        return m_bookmarkSnapshotRequest!=nullptr;
    }
    [[nodiscard]] QString bookmarkError() const { return m_bookmarkError; }
    [[nodiscard]] int bookmarkPendingCount() const noexcept {
        return static_cast<int>(m_bookmarkOutbox.size());
    }
    [[nodiscard]] QVariantList topicCatalog() const { return m_topicCatalog; }
    [[nodiscard]] bool topicsBusy() const noexcept { return m_topicCatalogRequest != nullptr; }
    [[nodiscard]] QString topicsError() const { return m_topicsError; }
    Q_INVOKABLE void fetchTopics();
    [[nodiscard]] QVariantList topicCastItems() const { return m_topicCastItems; }
    [[nodiscard]] bool topicCastsBusy() const noexcept {
        return m_topicCastsRequest != nullptr
            || (!m_activeCastTopic.isEmpty() && !cloudAuthorizationReady());
    }
    [[nodiscard]] bool topicCastsHasMore() const noexcept { return m_topicCastsHasMore; }
    [[nodiscard]] QString topicCastsError() const { return m_topicCastsError; }
    [[nodiscard]] QString activeCastTopic() const { return m_activeCastTopic; }
    Q_INVOKABLE void selectCastTopic(const QString& slug, const QString& authorFid = {});
    Q_INVOKABLE void loadMoreTopicCasts();
    Q_INVOKABLE void clearCastTopic();
    Q_INVOKABLE void saveCastTopics(const QString& castHash, const QStringList& slugs);
    [[nodiscard]] QVariantList bookmarkCollections() const { return m_bookmarkCollections; }
    [[nodiscard]] QVariantList bookmarkCollectionItems() const { return m_bookmarkCollectionItems; }
    [[nodiscard]] QVariantList bookmarkMembershipItems() const { return m_bookmarkMembershipItems; }
    [[nodiscard]] QString activeBookmarkCollection() const { return m_activeBookmarkCollection; }
    [[nodiscard]] bool bookmarkCollectionsBusy() const noexcept { return m_bookmarkCollectionRequest != nullptr; }
    [[nodiscard]] QString bookmarkCollectionsError() const { return m_bookmarkCollectionsError; }
    Q_INVOKABLE void requestBookmarkCollectionChoice(const QString& castHash);
    Q_INVOKABLE void refreshBookmarkCollections();
    Q_INVOKABLE void selectBookmarkCollection(const QString& id);
    Q_INVOKABLE void createBookmarkCollection(const QString& name);
    Q_INVOKABLE void renameBookmarkCollection(const QString& id, const QString& name,
                                              const QString& revision);
    Q_INVOKABLE void deleteBookmarkCollection(const QString& id, const QString& revision);
    Q_INVOKABLE void setBookmarkCollectionMembership(const QString& castHash,
                                                      const QString& collectionId, bool remove);

    /** Automatic account-owned profile storage; bearer never leaves native Qt. */
    Q_INVOKABLE void fetchCloudProfileExtras();
    Q_INVOKABLE void fetchProfileStatus(const QString& profileFid, const QString& network);
    Q_INVOKABLE void saveProfileStatus(const QString& mood,const QString& note,bool visible);

    /** Read the last server-confirmed OpenProof link display snapshot. */
    Q_INVOKABLE void refreshAccountConnectionsSnapshot();

    /** Re-read the bookmark change history on demand, without local data loss. */
    Q_INVOKABLE void refreshAccountBookmarks();
    Q_INVOKABLE void pushCloudProfileExtras(const QVariantMap& fields);

    /** Manual vanity URLs are self-asserted; OpenProof remains link authority. */
    Q_INVOKABLE void uploadManualLinkedInCloud();
    Q_INVOKABLE void restoreManualLinkedInCloud();

    /** Automatically record a durable local reading-list mutation for replay. */
    void recordBookmarkMutation(const QString& castId, bool deleted,
                                const QVariantMap& snapshot = {});

    /** Migrate existing local bookmarks once per verified account. */
    void migrateLocalBookmarks(const QStringList& ids);

    /** Persist the per-account notification seen watermark automatically. */
    void recordNotificationSeenAt(qulonglong fid, qlonglong observedAtMs);

    /** @brief Queue local composer edits and deletions for the verified FID. */
    void recordDraftMutation(qulonglong fid, bool deleted);

    /** @brief Acknowledge a server snapshot only after the editor applied it. */
    void confirmDraftSnapshot(qulonglong fid, int revision);

    /** Refresh the current account draft immediately on normal composer entry. */
    Q_INVOKABLE void refreshAccountDraft();

    /** Store a user-asserted public vanity URL in device-local state only.
     * Does not upgrade OpenProof verification or silently enable cloud sync. */
    Q_INVOKABLE void setManualLinkedInUrl(const QString& url);

    /** @brief Changes viewer identity, invalidating any delegated account
     * token and pending link work when FID changes or session signs out. */
    Q_INVOKABLE void setViewerFid(qulonglong fid);
    void setViewerNetwork(const QString& network);
    void setViewerPrincipal(qulonglong fid,const QString& network);

    /** @brief Starts a short-lived OpenProof device approval scoped to a
     * verified matching Farcaster FID, even for local Farcaster sign-ins. */
    Q_INVOKABLE void authorizeAccount();
    Q_INVOKABLE void refreshConnections();
    Q_INVOKABLE void connectProvider(const QString& provider);
    Q_INVOKABLE void disconnectProvider(const QString& provider, const QString& subject);
    Q_INVOKABLE void stopAuthorization();

    /** @brief Accepts the transient account grant from a *verified* OpenProof
     * login, never from QML. The same Farcaster FID must already own the GUI
     * account; other subjects/tokens are erased without affecting the session. */
    void acceptAuthenticatedGrant(QByteArray bearer, QString subject,
                                  std::uint64_t fid, int expiresSeconds);

    /** @brief Adopts the bounded, server-held OpenProof session issued by an
     * independently verified Farcaster custody recovery; never persists it. */
    void acceptRecoveryGrant(QByteArray ticket, QString subject,
                             std::uint64_t fid, int expiresSeconds);

    /** An already registered Farcaster signer proved ownership to the
     * same-origin Genycaster API. Accept only the active account's CSRF
     * capability; the HttpOnly cookie itself never crosses into Qt. */
    void acceptBrowserAccountSession(qulonglong fid, QByteArray csrf, bool deviceBound);
    void reportBrowserAccountSessionFailure(qulonglong fid, const QString& error);

    /** Fetch an authenticated, read-only Base Swap quote. No wallet secrets,
     * transaction signatures, or Mini App-supplied HTTP URLs are accepted.
     * The 0x key is retained server-side by the account-sync API. */
    void requestSwapQuote(const QString& requestId, const QVariantMap& parameters);
    void refreshSwapAvailability();

    /** @brief Refreshes public provider capabilities over bounded HTTPS.
     * Network or CORS errors preserve the last known display-only list. */
    Q_INVOKABLE void refresh();

    /** @brief Decodes a public provider catalog, excluding local login factors.
     * Invalid, oversized and incomplete payloads yield an empty list. */
    [[nodiscard]] static QStringList parseProviderCatalog(const QByteArray& json);

signals:
    void pushPreferencesChanged();
    void pushTargetRequested(const QString& kind, const QString& id);
    void swapAvailabilityChanged(bool available);
    void swapQuoteReceived(const QString& requestId, const QVariantMap& quote,
                           const QString& error);
    void stickerPacksChanged();
    void mutedProfilesChanged();
    void genyBuzzChanged();
    void proPlanChanged();
    void proEntitlementsChanged();
    void proBillingChanged();
    void proWalletChanged();
    void proWalletChallengeReady(const QString& id, const QString& message);
    void proWalletVerificationCompleted();
    void genyAssetsChanged();
    void stateChanged();
    void nativeEnrollmentRetryRequested();
    void cloudStateChanged();
    void feedbackChanged();
    void profileStatusChanged();
    void publicProfileExtrasChanged();
    void streakChanged();

    /** Emitted exactly once for each status save attempt (including rejected requests). */
    void profileStatusSaveFinished(bool saved, const QString& message);
    void topicsChanged();
    void topicCastsChanged();
    void bookmarkCollectionsChanged();
    void bookmarkCollectionChoiceRequested(const QString& castHash);
    void cloudProfileExtrasReceived(const QVariantMap& item);
    void cloudProfileExtrasSaved(const QVariantMap& item);
    void cloudBookmarkChangesReceived(const QVariantList& changes);
    void cloudNotificationSeenAtReceived(qulonglong fid, qlonglong observedAtMs);
    void cloudDraftSnapshotReceived(qulonglong fid, QByteArray document,
                                    bool deleted, int revision);

private:
    void startPushOperation(const QString& action, const QStringList& kinds = {});
    void pollPushOperation();
    [[nodiscard]] QString pushIntentKey() const;
    [[nodiscard]] bool pushDesiredEnabled() const;
    [[nodiscard]] QStringList preferredPushKinds() const;
    void reconcilePushIntent();
    void clearPushPreferences();
    void pushCloudRequest(const QString& path, const QString& verb, const QJsonObject& body,
                          std::function<void(int,const QJsonObject&)> done);
    void finishNativePush(const QString& error = {});
    void finishPushRegistration(int status, const QJsonObject& result);
    QByteArray m_pushPendingRegistration{};
    QString m_pushChallengeId{};
    QPointer<QNetworkReply> m_pushRequest{};
    QStringList m_pushRequestedKinds{};
    QString m_pushSubscriptionId{};
    quint64 m_pushSerial{};
    QVariantMap m_pushPreferences{};
    qint64 m_pushAutoAttemptAt{};
    qint64 m_pushLastRefreshAt{};
    QString m_pushDeferredAction;
    QStringList m_pushDeferredKinds;
    void drainPushDeferredAction();
    QTimer m_pushPoll{this};
#if defined(GENYCASTER_NATIVE_PUSH)
    bool m_pushRotationWake{};
    std::unique_ptr<genycaster::push::NativePushBridge> m_nativePush{};
#endif
    QString m_pushOperation{};
    qint64 m_pushDeadline{};
    [[nodiscard]] QString manualLinkedInSettingKey() const;
    void clearAccountGrant();
    void restoreAccountSession();
    void bootstrapAccountSession();
    void revokeAccountSession();
    void authorizeCloudRequest(QNetworkRequest& request) const;
    void restoreCachedConnections();
    void publishVerifiedConnectionsSnapshot();
    void publishPortableConnectionLabels();
    void saveCachedConnections() const;
    void sendAccountRequest(const QUrl& url, QByteArray body,
                            std::function<void(int, QByteArray)> callback);
    [[nodiscard]] QUrl gatewayActionUrl(const QString& suffix = {}) const;
    [[nodiscard]] bool isConnected(const QString& provider, const QString& subject = {}) const;
    void finishAction(QString error = {});
    void sendCloudProfileRequest(bool upload, const QVariantMap& fields = {});
    void sendCloudLinkedInRequest(bool upload);
    void pumpBookmarkChanges();
    void pumpNotificationSeenAt(bool upload = false);
    void pumpDraftChanges();
    void uploadDraftChange();
    [[nodiscard]] QString draftStorageKey() const;
    void reconcileLinkedIn();
    [[nodiscard]] QString bookmarkStorageKey() const;

    QNetworkAccessManager m_network{this};
    QSettings* m_settings{};
    BrowserOpenProofAuth m_authorization{this};
    QPointer<QNetworkReply> m_request{};
    QPointer<QNetworkReply> m_cloudRequest{};
    QPointer<QNetworkReply> m_swapQuoteRead{};
    QPointer<QNetworkReply> m_swapAvailabilityRead{};
    QTimer m_swapAvailabilityPoll{this};
    QPointer<QNetworkReply> m_feedbackRead{};
    QPointer<QNetworkReply> m_feedbackWrite{};
    QVariantMap m_feedbackStats{};
    QVariantList m_feedbackReports{};
    QString m_feedbackError{};
    bool m_feedbackSubmitted{};
    QPointer<QNetworkReply> m_profileStatusRead{};
    QPointer<QNetworkReply> m_publicProfileExtrasRead{};
    QVariantMap m_publicProfileExtras{};
    QString m_publicProfileExtrasFid{};
    QString m_publicProfileExtrasNetwork{};
    QPointer<QNetworkReply> m_streakRead{};
    QPointer<QNetworkReply> m_proPlanRequest{};
    QVariantMap m_proPlan{};
    QString m_proPlanError{};
    qint64 m_proPlanFetchedAt{};
    QPointer<QNetworkReply> m_proEntitlementsRead{};
    QPointer<QNetworkReply> m_proBillingRequest{};
    QPointer<QNetworkReply> m_proWalletRequest{};
    QString m_proWalletError{};
    bool m_proWalletVerified{};
    QVariantMap m_proQuote{};
    qulonglong m_proQuoteFid{};
    QString m_proBillingError{};
    QString m_pendingProPaymentHash{};
    QString m_pendingProPaymentQuoteId{};
    QTimer m_proPaymentPoll{};
    int m_proPaymentChecks{};
    QVariantMap m_proEntitlements{};
    qulonglong m_proEntitlementsFid{};
    qint64 m_proEntitlementsFetchedAt{};
    // Transport failures do not revoke verified Pro and must not start an
    // immediate network retry storm while a socket/backend is unavailable.
    qint64 m_proEntitlementsRetryAfter{};
    QPointer<QNetworkReply> m_genyAssetsRead{};
    QVariantMap m_genyAssets{};
    qulonglong m_genyAssetsFid{};
    qint64 m_genyAssetsFetchedAt{};
    QPointer<QNetworkReply> m_streakWrite{};
    QStringList m_pendingStreakCasts{};
    int m_streakRetryDelayMs{10'000};
    qint64 m_streakFetchedAtMs{};
    void pumpStreakWrites();
    QPointer<QNetworkReply> m_publicActivityRead{};
    qulonglong m_publicActivityFid{};
    QString m_publicActivitySource{QStringLiteral("casts")};
    QString m_publicActivityGithubLogin{};
    QPointer<QNetworkReply> m_streakPreferencesRead{};
    QPointer<QNetworkReply> m_stickerPacksRead{};
    QPointer<QNetworkReply> m_stickerPacksWrite{};
    QStringList m_stickerPackIds{};
    QString m_stickerPacksError{};
    qlonglong m_stickerPacksRevision{};
    qint64 m_stickerPacksFetchedAt{};
    bool m_stickerPacksLoaded{};
    QPointer<QNetworkReply> m_mutedProfilesRead{};
    QPointer<QNetworkReply> m_mutedProfilesWrite{};
    QPointer<QNetworkReply> m_buzzPreferenceRead{};
    QPointer<QNetworkReply> m_buzzPreferenceWrite{};
    QPointer<QNetworkReply> m_buzzSend{};
    QPointer<QNetworkReply> m_buzzInboxRead{};
    QPointer<QNetworkReply> m_buzzAck{};
    QVariantMap m_buzzPreferences{};
    QVariantList m_buzzInbox{};
    QString m_buzzError{};
    bool m_buzzPreferencesReady{};
    qint64 m_buzzPreferencesFetchedAt{};
    qulonglong m_buzzLastSentFid{};
    QStringList m_mutedProfileFids{};
    QString m_mutedProfilesError{};
    qlonglong m_mutedProfilesRevision{};
    qint64 m_mutedProfilesFetchedAt{};
    bool m_mutedProfilesLoaded{};
    QPointer<QNetworkReply> m_streakPreferencesWrite{};
    QPointer<QNetworkReply> m_streakLeaderboardRead{};
    QVariantMap m_streakPreferences{};
    QVariantList m_streakLeaderboard{};
    QString m_streakLeaderboardTrack{QStringLiteral("activity")};
    QVariantMap m_streak{};
    QString m_streakError{};
    QPointer<QNetworkReply> m_profileStatusWrite{};
    qulonglong m_profileStatusFid{};
    QString m_profileStatusNetwork{};
    qlonglong m_profileStatusRevision{};
    QVariantMap m_profileStatus{};
    QString m_profileStatusError{};
    QPointer<QNetworkReply> m_accountConnectionsRequest{};
    QPointer<QNetworkReply> m_portableConnectionsRequest{};
    bool m_portableConnectionsPublished{};
    QPointer<QNetworkReply> m_bookmarkSnapshotRequest{};
    bool m_bookmarkPreviewsReady{};
    QSet<QString> m_bookmarkPreviewSent{};
    QPointer<QNetworkReply> m_draftRequest{};
    QPointer<QNetworkReply> m_cloudProbe{};
    QPointer<QNetworkReply> m_topicCatalogRequest{};
    QPointer<QNetworkReply> m_topicSaveRequest{};
    QPointer<QNetworkReply> m_topicCastsRequest{};
    QVariantList m_topicCastItems{};
    qsizetype m_topicCastOffset{}; // Raw server offset, independent of deduped display count.
    QString m_activeCastTopic{};
    QString m_topicAuthorFid{};
    QString m_topicCastsError{};
    bool m_topicCastsHasMore{};
    std::uint64_t m_topicCastsGeneration{};
    void fetchTopicCastPage();
    QVariantList m_topicCatalog{};
    QVariantList m_topicOutbox{};
    int m_topicRetryDelayMs{10'000};
    QString m_topicsError{};
    QVariantList m_bookmarkCollections{};
    QVariantList m_bookmarkCollectionItems{};
    QVariantList m_bookmarkMembershipItems{};
    QString m_activeBookmarkCollection{};
    QString m_bookmarkCollectionsError{};
    QPointer<QNetworkReply> m_bookmarkCollectionRequest{};
    void pumpTopicWrites();
    [[nodiscard]] QString topicOutboxKey() const;
    void sendBookmarkCollectionRequest(const QString& resource, const QVariantMap& body,
                                       bool upload, const QString& queryId = {});
    // Cancel safely even when QNetworkReply::abort() emits finished() inline.
    void cancelAccountSessionRequest();
    QPointer<QNetworkReply> m_sessionRequest{};
    QPointer<QNetworkReply> m_accountProofRequest{};
    AccountProofSigner m_accountProofSigner{};
    bool m_accountProofAttempted{};
    bool m_accountProofAccessDenied{};
    bool m_proSessionRepairAttempted{};
    // Secure-store reads can block inside a nested QtKeychain event loop.
    // Worker completions must never outlive the active account/challenge.
    bool m_accountProofSigning{};
    std::uint64_t m_accountProofSignSerial{};
    QString m_accountProofError{};
    void beginSignedAccountSession();
    bool beginCloudDeviceSession(bool enroll, QString custody = {}, CloudCustodyPermit permit = {});
    CloudDeviceSigner m_cloudDeviceSigner{};
    CloudDeviceRetirer m_cloudDeviceRetirer{};
    void flushCloudRevocations();
    QPointer<QNetworkReply> m_cloudRevocationRequest{};
    QString m_cloudRevocationCursor{};
    bool m_cloudDeviceAttempted{};
    bool m_cloudDeviceVerified{};
    bool m_cloudServiceAvailable{};
    bool m_cloudSessionVerified{};
    bool m_sessionRevoking{};
    QByteArray m_cloudCsrf{};
    bool m_applyingCloudLinkedIn{};
    bool m_linkedInReconciled{};
    QUrl m_cloudUrl{};
    QString m_cloudError{};
    int m_cloudRevision{};
    QVariantMap m_cloudProfileExtras{};
    QTimer m_grantExpiry{this};
    QTimer m_connectionPoll{this};
    QTimer m_bookmarkPoll{this};
    QVariantList m_bookmarkOutbox{};
    QString m_bookmarkError{};
    QString m_bookmarkCursor{QStringLiteral("0")};
    bool m_legacyBookmarksPending{};
    QStringList m_legacyBookmarkCandidates{};
    QSet<QString> m_bookmarkHistoryKeys{};
    qlonglong m_notificationSeenAtMs{};
    qlonglong m_notificationRemoteAtMs{};
    int m_draftRevision{};
    int m_draftRemoteRevision{};
    qulonglong m_draftMutationSerial{};
    bool m_draftRemoteInitialized{};
    bool m_draftConflict{};
    QUrl m_gatewayUrl{};
    QUrl m_browserConnectionBaseUrl{};
    QByteArray m_accountBearer{};
    QString m_accountSubject{};
    QVariantList m_connections{};
    qulonglong m_viewerFid{};
    QString m_viewerNetwork{};
    QString m_nativeEnrollmentPhase{QStringLiteral("idle")};
    std::uint64_t m_grantGeneration{};
    bool m_authorizing{};
    bool m_verified{};
    bool m_cachedSnapshot{};
    bool m_actionBusy{};
    QString m_approvalUrl{};
    QString m_pendingProvider{};
    bool m_reconnectingLinkedIn{};
    int m_remainingPolls{};
    QUrl m_catalogUrl{};
    QUrl m_issuerUrl{};
    QStringList m_providers{};
    QString m_error{};
    bool m_loading{};
    bool m_catalogFallback{};
};
