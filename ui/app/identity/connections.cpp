#include "genycaster_deployment.hpp"
#include "connections.hpp"
#include "account_session_principal.hpp"
#include "cloud_device_retirement.hpp"

#include <QCoreApplication>
#if defined(GENYCASTER_NATIVE_PUSH)
using genycaster::push::NativePushBridge;
#endif
#include <QDateTime>
#include <QDebug>
#include <QDesktopServices>
#include <QGuiApplication>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QNetworkCookie>
#include <QNetworkCookieJar>
#include <QRegularExpression>
#include <QCryptographicHash>
#include <QSettings>
#include <QSysInfo>
#include <QTimer>
#if !defined(Q_OS_WASM)
#include <QFuture>
#include <QFutureWatcher>
#include <QtConcurrent>
#endif
#include <QUrlQuery>
#include <QUuid>

#include <algorithm>
#include <utility>

#if defined(Q_OS_WASM)
#include <emscripten/emscripten.h>

// Opening the popup must happen in the original user-click stack: opening
// after the asynchronous OpenProof handoff would be blocked in many browsers.
// Neither tokens nor account claims enter JavaScript; only an opaque handoff
// destination is passed after the backend creates its one-use ticket.
EM_JS(int, prepareGenycasterConnectionWindow, (), {
    try {
        const previous = window.__genycasterConnectionApproval;
        if (previous && !previous.closed) previous.close();
        const page = window.open('about:blank', '_blank', 'width=540,height=700');
        if (!page) return 0;
        page.opener = null;
        page.document.title = 'Genycaster - Connecting account';
        page.document.body.textContent = 'Connecting your account securely…';
        window.__genycasterConnectionApproval = page;
        return 1;
    } catch (_) {
        return 0;
    }
});
EM_JS(int, navigateGenycasterConnectionWindow, (const char* target), {
    try {
        const page = window.__genycasterConnectionApproval;
        if (!page || page.closed) return 0;
        page.location.replace(UTF8ToString(target));
        return 1;
    } catch (_) {
        return 0;
    }
});
EM_JS(void, closeGenycasterConnectionWindow, (), {
    const page = window.__genycasterConnectionApproval;
    window.__genycasterConnectionApproval = null;
    if (page && !page.closed) {
        try { page.close(); } catch (_) {}
    }
});
#endif

namespace {

[[nodiscard]] QUrl configuredUrl(const char* overrideName, const QString& jsonKey)
{
    // Build-time trusted deployment settings cannot be redirected via a
    // process environment inherited from another application or shell.
    Q_UNUSED(overrideName);
    QFile config{QStringLiteral(":/genycaster-config/public_endpoints.json")};
    if (!config.open(QIODevice::ReadOnly)) {
        return {};
    }
    const auto doc = QJsonDocument::fromJson(config.readAll());
    QUrl endpoint{doc.object().value(jsonKey).toString()};
    // WebAssembly and desktop use the same canonical account authority.
    // Never rewrite an HttpOnly account API URL to a retired sibling origin.
    return endpoint;
}

[[nodiscard]] bool trustedHttpsEndpoint(const QUrl& url)
{
    return url.isValid() && url.scheme() == QStringLiteral("https")
        && !url.host().isEmpty() && url.userInfo().isEmpty()
        && url.fragment().isEmpty() && url.port() == -1;
}

// Callbacks may run after a timeout closes the underlying SSL socket.
// bytesAvailable() alone is not evidence that QNetworkReply is readable;
// reading a closed device repeatedly emits Qt's "device not open" warnings.
// HTTP 4xx/5xx JSON error responses remain readable when Qt keeps their
// device open; only aborted/unavailable network transports are discarded.
[[nodiscard]] QByteArray readOpenReply(QNetworkReply* const reply)
{
    if (reply == nullptr || !reply->isOpen() || !reply->isReadable()
        || reply->bytesAvailable() <= 0)
        return {};
    const auto networkError = reply->error();
    if (networkError == QNetworkReply::TimeoutError
        || networkError == QNetworkReply::OperationCanceledError
        || (networkError != QNetworkReply::NoError
            && reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 0))
        return {};
    return reply->readAll();
}

// QNetworkReply::abort() may emit finished() synchronously on Qt backends.
// Detach the QPointer and its callbacks before calling abort(), so neither
// a reentrant completion nor a cancelled request can overwrite another
// account's session or invalidate the pointer used for deferred deletion.
void cancelNetworkReply(QPointer<QNetworkReply>& tracked, QObject* receiver)
{
    QPointer<QNetworkReply> pending = tracked;
    tracked.clear();
    if (!pending) return;
    QObject::disconnect(pending.data(), nullptr, receiver, nullptr);
    // A finished reply can remain QPointer-valid while its SSL socket is
    // already closed. Aborting it again triggers native Qt device warnings.
    if (pending->isRunning()) pending->abort();
    if (pending) pending->deleteLater();
}

[[nodiscard]] bool validProviderName(const QString& value)
{
    static const QRegularExpression allowed{QStringLiteral("^[a-z][a-z0-9-]{0,39}$")};
    return allowed.match(value).hasMatch();
}

[[nodiscard]] QVariantList offlineTopicCatalog()
{
    QVariantList result;
    for (const auto& slug : {QStringLiteral("art"), QStringLiteral("development"),
             QStringLiteral("photography"), QStringLiteral("design"),
             QStringLiteral("technology"), QStringLiteral("music"),
             QStringLiteral("writing"), QStringLiteral("science"),
             QStringLiteral("business"), QStringLiteral("gaming")}) {
        result.push_back(QVariantMap{{QStringLiteral("slug"), slug}});
    }
    return result;
}

} // namespace

OpenProofConnectionsController::OpenProofConnectionsController(QObject* parent, QSettings* settings)
    : QObject(parent),
      m_settings(settings),
      m_cloudUrl(configuredUrl("GENYCASTER_CLOUD_API_URL",
          QStringLiteral("genycasterCloudApiUrl"))),
      m_browserConnectionBaseUrl(configuredUrl("GENYCASTER_OPENPROOF_BROWSER_CONNECTION_BASE_URL",
          QStringLiteral("openproofBrowserConnectionBaseUrl"))),
      m_catalogUrl(configuredUrl("GENYCASTER_OPENPROOF_PROVIDERS_URL",
          QStringLiteral("openproofProviderCatalogUrl"))),
      m_issuerUrl(configuredUrl("GENYCASTER_OPENPROOF_ISSUER_URL",
          QStringLiteral("openproofIssuerUrl")))
{
    m_gatewayUrl = configuredUrl("GENYCASTER_OPENPROOF_CONNECTIONS_GATEWAY_URL",
        QStringLiteral("openproofConnectionsGatewayUrl"));
    QTimer::singleShot(0,this,[this] { refreshSwapAvailability(); });
#if !defined(Q_OS_WASM)
    // Revocation delivery does not depend on an authenticated viewer or cookie.
    auto* retirementTimer=new QTimer(this);
    retirementTimer->setInterval(30'000);
    connect(retirementTimer,&QTimer::timeout,this,&OpenProofConnectionsController::flushCloudRevocations);
    retirementTimer->start();
    QTimer::singleShot(0,this,&OpenProofConnectionsController::flushCloudRevocations);
#endif
#if defined(Q_OS_WASM) || defined(GENYCASTER_NATIVE_PUSH)
    m_pushPoll.setInterval(1000);
    connect(&m_pushPoll,&QTimer::timeout,this,&OpenProofConnectionsController::pollPushOperation);
#if defined(GENYCASTER_NATIVE_PUSH)
    m_nativePush=std::make_unique<NativePushBridge>(
#if defined(GENYCASTER_DESKTOP_SESSION_PUSH)
        m_cloudUrl,
#endif
        [this](NativePushBridge::Wake reason){
        if(!m_viewerFid || !m_cloudSessionVerified || !m_cloudDeviceVerified)return;
        if(reason==NativePushBridge::Wake::rotation)m_pushRotationWake=true;
        if(QGuiApplication::applicationState()!=Qt::ApplicationActive
#if defined(GENYCASTER_DESKTOP_SESSION_PUSH)
            &&reason!=NativePushBridge::Wake::activation
#endif
            )return;
        if(m_pushOperation.isEmpty()&&m_pushRotationWake){
            m_pushRotationWake=false;
            retryPushPreferences();
        }
        pollPushOperation();
    });
#endif
    if(auto* app=qobject_cast<QGuiApplication*>(QCoreApplication::instance()))
        connect(app,&QGuiApplication::applicationStateChanged,this,[this](Qt::ApplicationState state){
            if(state!=Qt::ApplicationActive){m_pushPoll.stop();return;}
            if(m_viewerFid && m_cloudSessionVerified && m_cloudDeviceVerified){
                if(m_pushOperation.isEmpty())refreshPushPreferences();
#if defined(GENYCASTER_NATIVE_PUSH)
                if(!m_pushOperation.isEmpty() || (m_pushPreferences.value(QStringLiteral("supported")).toBool()
                    && (!m_nativePush || !m_nativePush->eventDriven())))
                    if(!m_pushPoll.isActive())m_pushPoll.start();
                pollPushOperation();
#else
                if(!m_pushPoll.isActive())m_pushPoll.start();
#endif
            }
        });
#endif
    m_swapAvailabilityPoll.setInterval(120'000);
    connect(&m_swapAvailabilityPoll,&QTimer::timeout,this,
            &OpenProofConnectionsController::refreshSwapAvailability);
    m_swapAvailabilityPoll.start();
    m_proPaymentPoll.setSingleShot(true);
    connect(&m_proPaymentPoll, &QTimer::timeout, this, [this] {
        if (!m_pendingProPaymentHash.isEmpty() && !m_proBillingRequest &&
            m_proPaymentChecks < 80 && cloudAuthorizationReady())
            verifyProPaymentForQuote(m_pendingProPaymentQuoteId,m_pendingProPaymentHash);
    });
    m_grantExpiry.setSingleShot(true);
    connect(&m_grantExpiry, &QTimer::timeout, this, [this] {
        clearAccountGrant();
        restoreCachedConnections();
        if(m_cloudSessionVerified)m_bookmarkPoll.start();
        m_error.clear();
        emit stateChanged();
    });
    m_bookmarkPoll.setInterval(25'000);
    connect(&m_bookmarkPoll, &QTimer::timeout, this, [this] {
        if(!m_cloudSessionVerified && !m_sessionRequest
            && !m_accountBearer.isEmpty()
            && (m_verified || m_accountBearer.startsWith("recovery.")))
            bootstrapAccountSession();
        if (!m_cloudServiceAvailable) checkCloudService();
        else {
            // Connections are account data too: poll for changes made on
            // another signed-in device, not only at first authorization.
            m_linkedInReconciled = false;
            reconcileLinkedIn();
            publishPortableConnectionLabels();
            refreshAccountConnectionsSnapshot();
            pumpBookmarkChanges();
            pumpDraftChanges();
            pumpTopicWrites();
            pumpStreakWrites();
            // Rehydration may have raced the initial account view. Retry a
            // missing server snapshot on the normal account-data poll.
            if ((!m_streakFetchedAtMs ||
                 QDateTime::currentMSecsSinceEpoch()-m_streakFetchedAtMs > 120'000)
                && !m_streakRead && !m_streakWrite)
                fetchStreak();
        }
    });
    m_connectionPoll.setInterval(3'000);
    connect(&m_connectionPoll, &QTimer::timeout, this, [this] {
        if (!m_verified || m_pendingProvider.isEmpty()
            || --m_remainingPolls < 0) {
            finishAction(QStringLiteral("Connection confirmation timed out. Refresh to check status."));
            return;
        }
        refreshConnections();
    });
    // A safe, last-known public capability catalog, not linked-account status.
    // These are public-facing social reputation links, not sign-in methods.
    // Google, wallet and Farcaster identity remain managed by OpenProof and
    // are not advertised as a public social profile.
    m_providers = {
        QStringLiteral("x"), QStringLiteral("github"),
        QStringLiteral("linkedin"), QStringLiteral("telegram")
    };
    // These are display-only offline suggestions. A verified account's
    // PostgreSQL catalog replaces them, but changing viewers must never
    // strand the composer with an empty default Qt "unavailable" surface.
    m_topicCatalog = offlineTopicCatalog();

}

QStringList OpenProofConnectionsController::providers() const { return m_providers; }
bool OpenProofConnectionsController::loading() const noexcept { return m_loading; }
bool OpenProofConnectionsController::catalogFallback() const noexcept { return m_catalogFallback; }
QString OpenProofConnectionsController::error() const { return m_error; }
bool OpenProofConnectionsController::authorized() const noexcept { return m_verified; }
bool OpenProofConnectionsController::authorizing() const noexcept { return m_authorizing; }
QString OpenProofConnectionsController::approvalUrl() const { return m_approvalUrl; }
QVariantList OpenProofConnectionsController::connections() const { return m_connections; }
bool OpenProofConnectionsController::actionBusy() const noexcept { return m_actionBusy; }
bool OpenProofConnectionsController::cachedSnapshot() const noexcept { return m_cachedSnapshot; }
QString OpenProofConnectionsController::pendingProvider() const { return m_pendingProvider; }

QString OpenProofConnectionsController::manualLinkedInSettingKey() const
{
    if (m_accountSubject.isEmpty() || !trustedHttpsEndpoint(m_issuerUrl)) return {};
    const QByteArray owner = m_issuerUrl.toString(QUrl::FullyEncoded).toUtf8()
        + ':' + m_accountSubject.toUtf8();
    return QStringLiteral("genycaster/manualLinkedIn/")
        + QString::fromLatin1(QCryptographicHash::hash(owner, QCryptographicHash::Sha256).toHex());
}

QString OpenProofConnectionsController::manualLinkedInUrl() const
{
    if (!m_verified || !isConnected(QStringLiteral("linkedin")) || !m_settings) return {};
    const QString key = manualLinkedInSettingKey();
    return key.isEmpty() ? QString{} : m_settings->value(key).toString();
}

void OpenProofConnectionsController::setManualLinkedInUrl(const QString& candidate)
{
    if (!m_verified || !isConnected(QStringLiteral("linkedin")) || !m_settings) return;
    const QString value = candidate.trimmed();
    const QUrl parsed{value};
    static const QRegularExpression validPath{QStringLiteral("^/in/[A-Za-z0-9_-]{3,100}/?$")};
    if (!value.isEmpty() && !(parsed.isValid() && parsed.scheme() == QStringLiteral("https")
        && parsed.host() == QStringLiteral("www.linkedin.com")
        && parsed.port() == -1 && parsed.userInfo().isEmpty()
        && parsed.query().isEmpty() && parsed.fragment().isEmpty()
        && validPath.match(parsed.path()).hasMatch())) {
        m_error = QStringLiteral("Enter the full LinkedIn URL: https://www.linkedin.com/in/username");
        emit stateChanged();
        return;
    }
    const QString key = manualLinkedInSettingKey();
    if (key.isEmpty()) return;
    if (value.isEmpty()) m_settings->remove(key);
    else m_settings->setValue(key, QStringLiteral("https://www.linkedin.com") + parsed.path());
    m_settings->sync();
    if (!m_applyingCloudLinkedIn)
        m_settings->setValue(key + QStringLiteral(".cloudDirty"), true);
    for (auto& entry : m_connections) {
        auto item = entry.toMap();
        if (item.value(QStringLiteral("provider")).toString() != QStringLiteral("linkedin")) continue;
        item[QStringLiteral("manualProfileUrl")] = value.isEmpty()
            ? QString{} : QStringLiteral("https://www.linkedin.com") + parsed.path();
        entry = item;
    }
    saveCachedConnections();
    m_error.clear();
    emit stateChanged();
    // Every local edit is durable first, then propagated automatically.
    // Offline changes remain queued under the verified account.
    if (!m_applyingCloudLinkedIn && m_cloudServiceAvailable
        && !m_cloudRequest) uploadManualLinkedInCloud();
}


void OpenProofConnectionsController::refreshSwapAvailability()
{
    if (m_swapAvailabilityRead || !trustedHttpsEndpoint(m_cloudUrl)) {
        if (!trustedHttpsEndpoint(m_cloudUrl))
            emit swapAvailabilityChanged(false);
        return;
    }
    QUrl url=m_cloudUrl;
    url.setPath(QStringLiteral("/api/v1/cloud/swap/status"));
    QNetworkRequest request{url};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(7'000);
    request.setRawHeader("Accept","application/json");
    auto* const reply=m_network.get(request);
    m_swapAvailabilityRead=reply;
    connect(reply,&QNetworkReply::finished,this,[this,reply] {
        if (m_swapAvailabilityRead!=reply) {reply->deleteLater();return;}
        m_swapAvailabilityRead.clear();
        const int status=reply->attribute(
            QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QByteArray content=reply->isReadable()
            && reply->bytesAvailable()<=1024 ? readOpenReply(reply) : QByteArray{};
        reply->deleteLater();
        const auto document=QJsonDocument::fromJson(content);
        const QJsonObject response=document.isObject()?document.object():QJsonObject{};
        emit swapAvailabilityChanged(status==200
            && response.value(QStringLiteral("available")).toBool(false)
            && response.value(QStringLiteral("chainId")).toInt(0)==8453);
    });
}

void OpenProofConnectionsController::requestSwapQuote(
    const QString& requestId, const QVariantMap& parameters)
{
    // The runtime supplies these after checking CAIP-19 and obtaining an
    // EIP-1193 wallet account. This is a read-only server-authenticated quote,
    // not a transaction signing or payment action.
    static const QRegularExpression identifier{
        QStringLiteral("^[0-9a-fA-F-]{36}$")};
    if (!identifier.match(requestId).hasMatch()) return;
    if (!m_viewerFid || !cloudAuthorizationReady()
        || !trustedHttpsEndpoint(m_cloudUrl)) {
        emit swapQuoteReceived(requestId, {}, QStringLiteral("account_authorization_required"));
        return;
    }
    if (m_swapQuoteRead) {
        emit swapQuoteReceived(requestId, {}, QStringLiteral("swap_quote_busy"));
        return;
    }
    static const QRegularExpression ethereumAddress{
        QStringLiteral("^0x[0-9a-fA-F]{40}$")};
    static const QRegularExpression decimalAmount{
        QStringLiteral("^[1-9][0-9]{0,77}$")};
    const QString sellToken=parameters.value(QStringLiteral("sellToken")).toString();
    const QString buyToken=parameters.value(QStringLiteral("buyToken")).toString();
    const QString sellAmount=parameters.value(QStringLiteral("sellAmount")).toString();
    const QString taker=parameters.value(QStringLiteral("taker")).toString();
    const int slippage=parameters.value(QStringLiteral("slippageBps")).toInt();
    if (!sellToken.startsWith(QStringLiteral("eip155:8453/"))
        || !buyToken.startsWith(QStringLiteral("eip155:8453/"))
        || !decimalAmount.match(sellAmount).hasMatch()
        || !ethereumAddress.match(taker).hasMatch()
        || slippage < 10 || slippage > 300) {
        emit swapQuoteReceived(requestId, {}, QStringLiteral("invalid_swap_request"));
        return;
    }
    QUrl target=m_cloudUrl;
    target.setPath(QStringLiteral("/api/v1/cloud/swap/quote"));
    QNetworkRequest request{target};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(10'000);
    request.setRawHeader("Accept","application/json");
    request.setHeader(QNetworkRequest::ContentTypeHeader,
                      QStringLiteral("application/json"));
    authorizeCloudRequest(request);
    const QByteArray payload=QJsonDocument(QJsonObject{
        {QStringLiteral("sellToken"),sellToken},
        {QStringLiteral("buyToken"),buyToken},
        {QStringLiteral("sellAmount"),sellAmount},
        {QStringLiteral("taker"),taker},
        {QStringLiteral("slippageBps"),slippage},
    }).toJson(QJsonDocument::Compact);
    auto* const reply=m_network.post(request,payload);
    m_swapQuoteRead=reply;
    const auto viewer=m_viewerFid;
    const auto generation=m_grantGeneration;
    connect(reply,&QNetworkReply::finished,this,
            [this,reply,requestId,viewer,generation] {
        if (m_swapQuoteRead!=reply) {reply->deleteLater();return;}
        m_swapQuoteRead.clear();
        const int status=reply->attribute(
            QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QByteArray bytes=reply->isReadable()
                && reply->bytesAvailable()<=262144 ? readOpenReply(reply) : QByteArray{};
        reply->deleteLater();
        if (viewer!=m_viewerFid || generation!=m_grantGeneration
            || !cloudAuthorizationReady()) {
            emit swapQuoteReceived(requestId, {}, QStringLiteral("account_changed"));
            return;
        }
        const QJsonDocument document=QJsonDocument::fromJson(bytes);
        if (status!=200 || !document.isObject()) {
            // Do not echo untrusted service error messages or response bodies.
            emit swapQuoteReceived(requestId, {}, status==503
                ? QStringLiteral("quote_service_unavailable")
                : QStringLiteral("quote_request_failed"));
            return;
        }
        emit swapQuoteReceived(requestId,document.object().toVariantMap(),{});
    });
}

void OpenProofConnectionsController::authorizeCloudRequest(
    QNetworkRequest& request) const
{
    if (m_cloudSessionVerified && !m_cloudCsrf.isEmpty())
        request.setRawHeader("X-Genycaster-CSRF", m_cloudCsrf);
    else if (!m_accountBearer.isEmpty()
             && (m_verified || m_accountBearer.startsWith("recovery.")))
        request.setRawHeader("Authorization", "Bearer " + m_accountBearer);
}

QNetworkReply* OpenProofConnectionsController::requestVerifiedGitHubCalendar(
    const QString& login, const int year)
{
    // Reuse this controller's cookie jar and verified OpenProof bearer.
    // A separate QNetworkAccessManager would silently omit the account
    // session, producing an unrelated "sign in" error in the activity view.
    static const QRegularExpression githubLogin{
        QStringLiteral("^[A-Za-z0-9](?:[A-Za-z0-9-]{0,37}[A-Za-z0-9])?$")};
    const auto username = login.trimmed();
    if (!m_viewerFid || !cloudAuthorizationReady() || m_sessionRevoking
        || !trustedHttpsEndpoint(m_cloudUrl)
        || !githubLogin.match(username).hasMatch()
        || year < 2014 || year > QDateTime::currentDateTimeUtc().date().year()) {
        return nullptr;
    }
    QUrl url = m_cloudUrl;
    url.setPath(QStringLiteral("/api/v1/cloud/github_contributions"));
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("username"), username);
    query.addQueryItem(QStringLiteral("year"), QString::number(year));
    url.setQuery(query);
    QNetworkRequest request{url};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(10'000);
    request.setRawHeader("Accept", "application/json");
    authorizeCloudRequest(request);
    return m_network.get(request);
}

void OpenProofConnectionsController::setAccountProofSigner(AccountProofSigner signer)
{
    m_accountProofSigner = std::move(signer);
    // The runtime's secure vault may finish initialization after an account
    // has already been restored locally. Retry its account cookie silently.
    if (m_accountProofSigner && m_viewerFid && !cloudAuthorizationReady()
        && !m_sessionRequest && !m_accountProofRequest && !m_sessionRevoking)
        restoreAccountSession();
}

void OpenProofConnectionsController::setCloudDeviceSigner(CloudDeviceSigner signer)
{
    m_cloudDeviceSigner = std::move(signer);
}

void OpenProofConnectionsController::setCloudDeviceRetirer(CloudDeviceRetirer retire)
{
    m_cloudDeviceRetirer=std::move(retire);
    flushCloudRevocations();
}

void OpenProofConnectionsController::flushCloudRevocations()
{
#if !defined(Q_OS_WASM)
    namespace retirement=genycaster::identity::cloud_retirement;
    if(m_cloudDeviceRetirer)m_cloudDeviceRetirer();
    if(m_cloudRevocationRequest||!trustedHttpsEndpoint(m_cloudUrl)||
       m_cloudUrl.adjusted(QUrl::RemovePath|QUrl::RemoveQuery|QUrl::RemoveFragment)!=
          QUrl{QString::fromUtf8(genycaster::deployment::publicOrigin.data())})return;
    auto store=retirement::settings();
    const auto receiptKeys=retirement::receipts(store);
    if(receiptKeys.isEmpty())return;
    auto it=std::upper_bound(receiptKeys.cbegin(),receiptKeys.cend(),m_cloudRevocationCursor);
    if(it==receiptKeys.cend())it=receiptKeys.cbegin();
    const auto slot=*it;
    m_cloudRevocationCursor=slot;
    const auto body=store.value(slot).toByteArray();
    if(body.isEmpty()||body.size()>1024)return;
    QUrl url=m_cloudUrl;
    url.setPath(QStringLiteral("/api/v1/cloud/session/device/revoke"));
    url.setQuery(QString{});
    QNetworkRequest request{url};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,QNetworkRequest::ManualRedirectPolicy);
    request.setAttribute(QNetworkRequest::CookieLoadControlAttribute,QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::CookieSaveControlAttribute,QNetworkRequest::Manual);
    request.setTransferTimeout(10'000);
    request.setHeader(QNetworkRequest::ContentTypeHeader,QStringLiteral("application/json"));
    request.setRawHeader("Accept","application/json");
    request.setRawHeader("Origin",QByteArray{genycaster::deployment::publicOrigin.data()});
    auto* reply=m_network.post(request,body);
    m_cloudRevocationRequest=reply;
    connect(reply,&QNetworkReply::finished,this,[this,reply,slot,body]{
        m_cloudRevocationRequest.clear();
        const auto status=reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto data=reply->bytesAvailable()<=1024?readOpenReply(reply):QByteArray{};
        reply->deleteLater();
        if(status!=200||!QJsonDocument::fromJson(data).object().value(QStringLiteral("revoked")).toBool())return;
        auto receiptStore=genycaster::identity::cloud_retirement::settings();
        if(receiptStore.value(slot).toByteArray()==body){receiptStore.remove(slot);receiptStore.sync();}
    });
#endif
}

void OpenProofConnectionsController::enrollNativeCloudDevice(
    const qulonglong fid, QString custody, CloudCustodyPermit permit)
{
    if (fid != m_viewerFid || m_viewerNetwork != QStringLiteral("hypersnap") || !permit) return;
    cancelAccountSessionRequest();
    m_cloudDeviceAttempted=false;
    (void)beginCloudDeviceSession(true,std::move(custody),std::move(permit));
}

bool OpenProofConnectionsController::beginCloudDeviceSession(
    const bool enroll, QString custody, CloudCustodyPermit permit)
{
#if defined(Q_OS_WASM)
    Q_UNUSED(enroll); Q_UNUSED(custody); Q_UNUSED(permit);
    return false;
#else
    if (!m_cloudDeviceSigner || !m_viewerFid || m_cloudDeviceAttempted ||
        m_accountProofAccessDenied ||
        m_accountProofSigning || m_accountProofRequest || m_sessionRequest || m_sessionRevoking ||
        !trustedHttpsEndpoint(m_cloudUrl) ||
        m_cloudUrl.adjusted(QUrl::RemovePath|QUrl::RemoveQuery|QUrl::RemoveFragment) !=
            QUrl{QString::fromUtf8(genycaster::deployment::publicOrigin.data())}) return false;
    const auto viewer=m_viewerFid;
    const auto network=m_viewerNetwork;
    if(network!=QStringLiteral("farcaster")&&network!=QStringLiteral("hypersnap"))return false;
    if(enroll && (network==QStringLiteral("farcaster")?m_accountBearer.isEmpty():!permit))return false;
    m_cloudDeviceAttempted=true;
    const auto generation=m_grantGeneration;
    const auto serial=++m_accountProofSignSerial;
    const auto current=[this,viewer,network,generation,serial] {
        return viewer==m_viewerFid&&network==m_viewerNetwork&&generation==m_grantGeneration&&
            serial==m_accountProofSignSerial&&!m_sessionRevoking;
    };
    const auto fallback=[this,current,enroll,network] {
        if(!current())return;
        m_accountProofSigning=false;
        // Rollout compatibility. A strict server rejects the legacy social proof.
        if(enroll&&network==QStringLiteral("farcaster")&&!m_accountBearer.isEmpty())
            bootstrapAccountSession();
        else if(!m_cloudSessionVerified&&!m_accountProofAttempted)beginSignedAccountSession();
        emit stateChanged();
    };
    const auto request=[this](const QString& path) {
        QUrl url=m_cloudUrl;url.setPath(path);url.setQuery(QString{});
        QNetworkRequest result{url};
        result.setAttribute(QNetworkRequest::RedirectPolicyAttribute,QNetworkRequest::ManualRedirectPolicy);
        result.setTransferTimeout(10'000);
        result.setHeader(QNetworkRequest::ContentTypeHeader,QStringLiteral("application/json"));
        result.setRawHeader("Accept","application/json");
        result.setRawHeader("Origin",QByteArray{genycaster::deployment::publicOrigin.data()});
        return result;
    };
    const auto signer=m_cloudDeviceSigner;
    const auto purpose=enroll?QStringLiteral("enroll"):QStringLiteral("restore");
    m_accountProofSigning=true;
    emit stateChanged();
    auto* prepareWatcher=new QFutureWatcher<std::optional<AccountSignerProof>>(this);
    connect(prepareWatcher,&QFutureWatcher<std::optional<AccountSignerProof>>::finished,this,
      [this,prepareWatcher,current,fallback,request,signer,viewer,network,purpose,enroll,
       custody=std::move(custody),permit=std::move(permit)]() mutable {
        auto prepared=prepareWatcher->result();
        prepareWatcher->deleteLater();
        if(!current())return;
        m_accountProofSigning=false;
        if (prepared && prepared->authorizationDenied) {
            m_accountProofAccessDenied=true;
            m_accountProofError=QStringLiteral("account_signer_unavailable");
            emit stateChanged();
            return;
        }
        static const QRegularExpression keyFormat{QStringLiteral("^[0-9a-f]{64}$")};
        if(!prepared||!keyFormat.match(prepared->publicKeyHex).hasMatch()){fallback();return;}
        const QString key=prepared->publicKeyHex;
        auto completeDeviceProof=std::move(prepared->completeDeviceProof);
        const QJsonObject fields{{QStringLiteral("purpose"),purpose},{QStringLiteral("network"),network},
            {QStringLiteral("fid"),QString::number(viewer)},{QStringLiteral("public_key"),key}};
        auto* challenge=m_network.post(request(QStringLiteral("/api/v1/cloud/session/device/challenge")),
            QJsonDocument{fields}.toJson(QJsonDocument::Compact));
        m_accountProofRequest=challenge;
        connect(challenge,&QNetworkReply::finished,this,
          [this,challenge,current,fallback,request,signer,viewer,network,enroll,key,fields,
           completeDeviceProof=std::move(completeDeviceProof),
           custody=std::move(custody),permit=std::move(permit)]() mutable {
            if(m_accountProofRequest!=challenge){challenge->deleteLater();return;}
            m_accountProofRequest.clear();
            const int code=challenge->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            const auto data=challenge->bytesAvailable()<=2048?readOpenReply(challenge):QByteArray{};
            challenge->deleteLater();
            if(!current())return;
            const auto object=QJsonDocument::fromJson(data).object();
            const QString nonce=object.value(QStringLiteral("nonce")).toString();
            static const QRegularExpression nonceFormat{QStringLiteral("^[A-Za-z0-9_-]{43}$")};
            bool valid=code==200&&nonceFormat.match(nonce).hasMatch();
            for(auto it=fields.constBegin();it!=fields.constEnd();++it)
                valid=valid&&object.value(it.key())==it.value();
            if(!valid){
                if(enroll&&(code==404||code==503))fallback();
                else {m_accountProofError=QStringLiteral("account_session_unavailable");emit stateChanged();}
                return;
            }
            struct DeviceProof final {std::optional<AccountSignerProof> keyProof;std::optional<QString> custodyProof;};
            auto* watcher=new QFutureWatcher<DeviceProof>(this);
            m_accountProofSigning=true;
            emit stateChanged();
            connect(watcher,&QFutureWatcher<DeviceProof>::finished,this,
              [this,watcher,current,fallback,request,fields,nonce,custody,enroll,network,key,
               preparedAuthorization=static_cast<bool>(completeDeviceProof)] {
                const auto proof=watcher->result();
                watcher->deleteLater();
                if(!current())return;
                m_accountProofSigning=false;
                static const QRegularExpression sigFormat{QStringLiteral("^[0-9a-f]{128}$")};
                if(!proof.keyProof||proof.keyProof->publicKeyHex!=key||
                    !sigFormat.match(proof.keyProof->signatureHex).hasMatch()||
                    (enroll&&network==QStringLiteral("hypersnap")&&!proof.custodyProof)){
                    if ((proof.keyProof && proof.keyProof->authorizationDenied) ||
                        preparedAuthorization) {
                        if (proof.keyProof && proof.keyProof->authorizationDenied)
                            m_accountProofAccessDenied=true;
                        m_accountProofError=QStringLiteral("account_signer_unavailable");
                        emit stateChanged();
                        return;
                    }
                    fallback();return;
                }
                QJsonObject body=fields;
                body.insert(QStringLiteral("nonce"),nonce);
                body.insert(QStringLiteral("signature"),proof.keyProof->signatureHex);
                auto req=request(QStringLiteral("/api/v1/cloud/session/device/proof"));
                if(enroll&&network==QStringLiteral("farcaster")){
                    if(m_accountBearer.isEmpty()){fallback();return;}
                    req.setRawHeader("Authorization","Bearer "+m_accountBearer);
                }
                if(proof.custodyProof){
                    body.insert(QStringLiteral("custody_address"),custody);
                    body.insert(QStringLiteral("custody_signature"),*proof.custodyProof);
                }
                auto* reply=m_network.post(req,QJsonDocument{body}.toJson(QJsonDocument::Compact));
                m_accountProofRequest=reply;
                connect(reply,&QNetworkReply::finished,this,[this,reply,current,fallback] {
                    if(m_accountProofRequest!=reply){reply->deleteLater();return;}
                    m_accountProofRequest.clear();
                    const int status=reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
                    reply->deleteLater();
                    if(!current())return;
                    if(status!=200){
                        // Rejected device credentials never downgrade to social proof.
                        m_accountProofError=status==401?QStringLiteral("account_session_unavailable"):
                            QStringLiteral("account_service_unavailable");
                        emit stateChanged();return;
                    }
                    m_cloudSessionVerified=false;
                    m_cloudCsrf.clear();
                    restoreAccountSession();
                });
              });
            watcher->setFuture(QtConcurrent::run(
              [signer,viewer,network,enroll,key,nonce,
               completeDeviceProof=std::move(completeDeviceProof),permit=std::move(permit)]() mutable {
                DeviceProof proof{};
                if (completeDeviceProof) {
                    if (auto signature=completeDeviceProof(nonce))
                        proof.keyProof=AccountSignerProof{key,std::move(*signature)};
                    completeDeviceProof={};
                } else {
                    proof.keyProof=signer(viewer,network,enroll,key,nonce);
                }
                if(proof.keyProof && !proof.keyProof->authorizationDenied &&
                   !proof.keyProof->signatureHex.isEmpty() && permit)
                    proof.custodyProof=permit(key,nonce);
                permit={};
                return proof;
              }));
          });
      });
    prepareWatcher->setFuture(QtConcurrent::run([signer,viewer,network,enroll]{
        return signer(viewer,network,enroll,QString{},QString{});
    }));
    QTimer::singleShot(45'000,this,[this,current]{
        if(!current()||(!m_accountProofSigning&&!m_accountProofRequest))return;
        cancelAccountSessionRequest();
        m_cloudDeviceAttempted=true;
        m_accountProofError=QStringLiteral("account_service_unavailable");
        emit stateChanged();
    });
    return true;
#endif
}

void OpenProofConnectionsController::beginSignedAccountSession()
{
    // Account membership is not inferred from a local FID or vault key.
    // A fresh one-use challenge is verified against the network's signer
    // registry by the account service before a session cookie is issued.
    if (!m_viewerFid || !m_accountProofSigner || m_accountProofRequest
        || m_accountProofAccessDenied || m_accountProofSigning || m_accountProofAttempted
        || m_sessionRequest || m_sessionRevoking
        || m_cloudUrl.scheme() != QStringLiteral("https")
        || m_cloudUrl.adjusted(QUrl::RemovePath | QUrl::RemoveQuery | QUrl::RemoveFragment)
            != QUrl{QString::fromUtf8(genycaster::deployment::publicOrigin.data())})
        return;
    m_accountProofAttempted = true;
    m_accountProofError.clear();

    auto makeRequest = [this](const QString& path) {
        QUrl url = m_cloudUrl;
        url.setPath(path);
        url.setQuery(QString{});
        QNetworkRequest request{url};
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                             QNetworkRequest::ManualRedirectPolicy);
        request.setTransferTimeout(10'000);
        request.setHeader(QNetworkRequest::ContentTypeHeader,
                          QStringLiteral("application/json"));
        request.setRawHeader("Accept", "application/json");
        // Native Qt is not a website. Explicitly bind this first-party proof
        // to the same official origin that browser CSRF checks require.
        request.setRawHeader("Origin", QByteArray{genycaster::deployment::publicOrigin.data()});
        return request;
    };
    const auto viewer = m_viewerFid;
    const auto generation = m_grantGeneration;
    const QByteArray body = QJsonDocument{QJsonObject{
        {QStringLiteral("fid"), QString::number(viewer)}}}
        .toJson(QJsonDocument::Compact);
    auto* challenge = m_network.post(
        makeRequest(QStringLiteral("/api/v1/cloud/session/challenge")), body);
    m_accountProofRequest = challenge;
    emit stateChanged();
    connect(challenge, &QNetworkReply::finished, this,
        [this, challenge, viewer, generation, makeRequest] {
        if (m_accountProofRequest != challenge) {
            challenge->deleteLater();
            return;
        }
        m_accountProofRequest.clear();
        const int status = challenge->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto bytes = challenge->bytesAvailable() <= 2048
            ? readOpenReply(challenge) : QByteArray{};
        challenge->deleteLater();
        if (viewer != m_viewerFid || generation != m_grantGeneration) return;
        if (status != 200) {
            m_accountProofError = status == 0 || status >= 500
                ? QStringLiteral("account_service_unavailable")
                : QStringLiteral("account_session_unavailable");
            emit stateChanged();
            return;
        }
        const auto document = QJsonDocument::fromJson(bytes);
        const auto object = document.isObject() ? document.object() : QJsonObject{};
        const QString nonce = object.value(QStringLiteral("nonce")).toString();
        static const QRegularExpression noncePattern{
            QStringLiteral("^[A-Za-z0-9_-]{43}$")};
        if (object.value(QStringLiteral("fid")).toString() != QString::number(viewer)
            || !noncePattern.match(nonce).hasMatch()) {
            m_accountProofError = QStringLiteral("invalid_account_challenge");
            emit stateChanged();
            return;
        }

        // The native QtKeychain vault runs a nested QEventLoop while talking
        // to the OS credential store. Calling it in QNetworkReply::finished
        // freezes the GUI (and the modal Pro drawer) on slow Windows vaults.
        // Keep network requests on the GUI thread, and run *only* the signer
        // work on QtConcurrent's pool. A generation/serial gate rejects
        // responses from accounts, challenges or sessions that changed.
        auto submitProof = [this, viewer, generation, nonce, makeRequest](
            std::optional<AccountSignerProof> proof) {
        if (viewer != m_viewerFid || generation != m_grantGeneration
            || m_sessionRevoking) return;
        static const QRegularExpression publicKeyPattern{
            QStringLiteral("^[0-9a-f]{64}$")};
        static const QRegularExpression signaturePattern{
            QStringLiteral("^[0-9a-f]{128}$")};
        if (proof && proof->authorizationDenied)
            m_accountProofAccessDenied=true;
        if (!proof || proof->authorizationDenied || !publicKeyPattern.match(proof->publicKeyHex).hasMatch()
            || !signaturePattern.match(proof->signatureHex).hasMatch()) {
            m_accountProofError = QStringLiteral("account_signer_unavailable");
            emit stateChanged();
            return;
        }
        const QByteArray signedBody = QJsonDocument{QJsonObject{
            {QStringLiteral("fid"), QString::number(viewer)},
            {QStringLiteral("nonce"), nonce},
            {QStringLiteral("public_key"), proof->publicKeyHex},
            {QStringLiteral("signature"), proof->signatureHex}}}
            .toJson(QJsonDocument::Compact);
        auto* signedReply = m_network.post(
            makeRequest(QStringLiteral("/api/v1/cloud/session/proof")), signedBody);
        m_accountProofRequest = signedReply;
        emit stateChanged();
        connect(signedReply, &QNetworkReply::finished, this,
            [this, signedReply, viewer, generation] {
            if (m_accountProofRequest != signedReply) {
                signedReply->deleteLater();
                return;
            }
            m_accountProofRequest.clear();
            const int code = signedReply->attribute(
                QNetworkRequest::HttpStatusCodeAttribute).toInt();
            signedReply->deleteLater();
            if (viewer != m_viewerFid || generation != m_grantGeneration) return;
            if (code != 200) {
                // A gateway/hosting outage is NOT evidence that the Signer
                // is invalid. Never send native users to custody approval
                // merely because Nginx returned a temporary HTTP 503.
                m_accountProofError = code == 0 || code >= 500
                    ? QStringLiteral("account_service_unavailable")
                    : QStringLiteral("account_proof_not_accepted");
                emit stateChanged();
                return;
            }
            // The reply alone is never accepted as proof of a retained cookie.
            // Re-read the owner and CSRF secret through the same cookie jar.
            restoreAccountSession();
            emit stateChanged();
        });
        };
#if defined(Q_OS_WASM)
        // Single-threaded browser builds never register a native vault.
        std::optional<AccountSignerProof> proof;
        try {
            if (m_accountProofSigner) proof = m_accountProofSigner(viewer, nonce);
        } catch (...) {}
        submitProof(std::move(proof));
#else
        m_accountProofSigning = true;
        const std::uint64_t serial = ++m_accountProofSignSerial;
        emit stateChanged();
        auto signedFuture = std::make_shared<QFuture<std::optional<AccountSignerProof>>>(
            QtConcurrent::run([signer = m_accountProofSigner, viewer, nonce] {
                try {
                    if (signer) return signer(viewer, nonce);
                } catch (...) {}
                return std::optional<AccountSignerProof>{};
            }));
        auto* watcher = new QFutureWatcher<void>(this);
        connect(watcher, &QFutureWatcher<void>::finished, this,
            [this, watcher, signedFuture, serial, viewer, generation,
             submitProof = std::move(submitProof)]() mutable {
            watcher->deleteLater();
            // Never use an account proof after sign-out, cancellation, or
            // a second challenge. No wallet or cookie is stored by the worker.
            if (!m_accountProofSigning || serial != m_accountProofSignSerial
                || viewer != m_viewerFid || generation != m_grantGeneration)
                return;
            m_accountProofSigning = false;
            emit stateChanged();
            submitProof(signedFuture->result());
        });
        watcher->setFuture(*signedFuture);
        // OS credential stores occasionally never answer (locked Windows
        // credential provider, unavailable desktop keychain). Do not leave
        // the Pro sheet in a perpetual "Restoring" state. The worker may
        // finish later but its serial is revoked and its proof discarded.
        QTimer::singleShot(20'000, this, [this, serial, viewer, generation] {
            if (!m_accountProofSigning || serial != m_accountProofSignSerial
                || viewer != m_viewerFid || generation != m_grantGeneration)
                return;
            ++m_accountProofSignSerial;
            m_accountProofSigning = false;
            m_accountProofError = QStringLiteral("account_signer_unavailable");
            emit stateChanged();
        });
#endif
    });
}

void OpenProofConnectionsController::restoreAccountSession()
{
    if (!m_viewerFid || !trustedHttpsEndpoint(m_cloudUrl)
        || m_sessionRevoking || m_sessionRequest || m_accountProofSigning) return;
#if !defined(Q_OS_WASM)
    // Native Qt's account session is kept in QNetworkAccessManager's in-memory
    // cookie jar. A fresh process has no session cookie, so probing the
    // protected GET /api/v1/cloud/session only produces an expected 401
    // (and a misleading qt.network.http2 "Host requires authentication").
    // Start the one-use, server-verified signer challenge directly instead.
    // Crucially, this never treats a missing cookie as authentication:
    // only the successful signed proof AND subsequent same-origin cookie GET
    // may set m_cloudSessionVerified.
    const auto cookieJar = m_network.cookieJar();
    const auto cookies = cookieJar ? cookieJar->cookiesForUrl(m_cloudUrl)
                                   : QList<QNetworkCookie>{};
    const bool hasAccountCookie = std::any_of(cookies.cbegin(), cookies.cend(),
        [](const QNetworkCookie& cookie) {
            return cookie.name() == QByteArrayLiteral("__Host-genycaster-account");
        });
    if (!hasAccountCookie) {
        if (beginCloudDeviceSession(false)) return;
        if (m_accountProofSigner && !m_accountProofAttempted
            && !m_accountProofRequest) {
            beginSignedAccountSession();
        } else if (!m_accountProofRequest) {
            // A server that did not set or retain the HttpOnly cookie cannot
            // be considered authenticated, even if it accepted a proof.
            m_accountProofError = m_accountProofSigner
                ? QStringLiteral("account_session_unavailable")
                : QStringLiteral("account_signer_unavailable");
            emit stateChanged();
        }
        return;
    }
#endif
    QUrl url=m_cloudUrl;
    url.setPath(QStringLiteral("/api/v1/cloud/session"));
    auto request=QNetworkRequest{url};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(9'000);
    request.setRawHeader("Accept","application/json");
    auto* reply=m_network.get(request);
    m_sessionRequest=reply;
    emit stateChanged();
    const auto generation=m_grantGeneration;
    const auto viewer=m_viewerFid;
    connect(reply,&QNetworkReply::finished,this,[this,reply,generation,viewer] {
        // An obsolete request can never adopt a new viewer/session.
        if (m_sessionRequest != reply) {
            reply->deleteLater();
            return;
        }
        m_sessionRequest.clear();
        emit stateChanged();
        const auto status=reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        // A previous account-session GET may be cancelled when a freshly
        // verified recovery bearer arrives. Do not read a closed reply:
        // QNetworkReply::abort() can synchronously emit finished() on Qt backends.
        const auto bytes=status==200 && reply->isReadable()
            && reply->bytesAvailable()<8192 ? readOpenReply(reply) : QByteArray{};
        reply->deleteLater();
        if(generation!=m_grantGeneration || viewer!=m_viewerFid) return;
        if (status != 200) {
            if(status==401&&m_cloudSessionVerified){
                m_cloudSessionVerified=false;
                m_cloudDeviceVerified=false;
                m_cloudCsrf.fill('\0');
                m_cloudCsrf.clear();
                m_cloudDeviceAttempted=false;
                m_accountProofAttempted=false;
                emit stateChanged();
#if defined(Q_OS_WASM)
                retryAccountSession();return;
#endif
            }
            if (status == 401 && beginCloudDeviceSession(false)) return;
            if (status == 401 && m_accountProofSigner && !m_accountProofAttempted)
                beginSignedAccountSession();
            else {
                m_accountProofError = status == 0 || status >= 500
                    ? QStringLiteral("account_service_unavailable")
                    : status == 401 && !m_accountProofSigner
                      ? QStringLiteral("account_signer_unavailable")
                      : QStringLiteral("account_session_unavailable");
                emit stateChanged();
            }
            return;
        }
        const auto doc=QJsonDocument::fromJson(bytes);
        if(!doc.isObject())return;
        const auto data=doc.object();
        const auto csrf=data.value(QStringLiteral("csrf_token")).toString().toUtf8();
        if(!genycaster::identity::matchesAccountSessionPrincipal(data, viewer, m_issuerUrl, m_viewerNetwork)
            || csrf.size()!=43){
            m_cloudSessionVerified=false;m_cloudDeviceVerified=false;
            m_cloudCsrf.fill('\0');m_cloudCsrf.clear();
            m_accountProofError=QStringLiteral("account_session_unavailable");emit stateChanged();return;
        }
        const bool unchanged=m_cloudSessionVerified&&m_cloudCsrf==csrf;
        m_cloudSessionVerified=true;
        m_cloudDeviceVerified=data.value(QStringLiteral("auth_source")).toString()==QStringLiteral("device");
        m_cloudCsrf=csrf;
#if defined(GENYCASTER_NATIVE_PUSH)
        if(m_cloudDeviceVerified) {
            if(!unchanged)retryPushPreferences();
            if(!m_pushOperation.isEmpty() || (m_pushPreferences.value(QStringLiteral("supported")).toBool()
                    && (!m_nativePush || !m_nativePush->eventDriven())))
                if(!m_pushPoll.isActive())m_pushPoll.start();
            pollPushOperation();
        }
#endif
        m_accountProofError.clear();
        if(unchanged){emit stateChanged();return;}
        fetchTopics();
        refreshBookmarkCollections();
        m_bookmarkPoll.start();
        publishPortableConnectionLabels();
        if(!m_portableConnectionsRequest)refreshAccountConnectionsSnapshot();
        fetchStreak();
        fetchStreakPreferences();
        emit stateChanged();
        fetchProEntitlements(false);
        if(m_cloudServiceAvailable) {
            pumpBookmarkChanges();
            pumpNotificationSeenAt();
            pumpDraftChanges();
        } else checkCloudService();
    });
}

void OpenProofConnectionsController::cancelAccountSessionRequest()
{
    // Cancelling a network session must invalidate any still-running vault
    // operation; QtConcurrent work finishes independently of this QObject.
    ++m_accountProofSignSerial;
    const bool wasSigning = m_accountProofSigning;
    m_accountProofSigning = false;
    cancelNetworkReply(m_sessionRequest, this);
    cancelNetworkReply(m_accountProofRequest, this);
    if (wasSigning) emit stateChanged();
}

void OpenProofConnectionsController::bootstrapAccountSession()
{
    if(!m_viewerFid || m_accountBearer.isEmpty()
        || m_accountProofAccessDenied
        || !(m_verified || m_accountBearer.startsWith("recovery."))
        || m_sessionRevoking || m_cloudDeviceVerified
        || !trustedHttpsEndpoint(m_cloudUrl))return;
    cancelAccountSessionRequest();
    if (beginCloudDeviceSession(true)) return;
#if defined(Q_OS_WASM)
    if(!m_cloudDeviceAttempted&&m_viewerNetwork==QStringLiteral("farcaster")) {
        const QByteArray fid=QString::number(m_viewerFid).toUtf8();
        m_cloudDeviceAttempted=true;
        const int started=EM_ASM_INT({
            const bridge=window.__genycasterBrowserSigning;
            return bridge&&bridge.retryAccountSession(UTF8ToString($0,$1),UTF8ToString($2,$3))?1:0;
        },fid.constData(),fid.size(),m_accountBearer.constData(),m_accountBearer.size());
        if(started)return;
    }
#endif
    if(m_cloudSessionVerified)return;
    QUrl url=m_cloudUrl;
    url.setPath(QStringLiteral("/api/v1/cloud/session"));
    auto request=QNetworkRequest{url};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(9'000);
    request.setRawHeader("Accept","application/json");
    request.setRawHeader("Authorization","Bearer "+m_accountBearer);
    auto* reply=m_network.post(request,QByteArray{});
    m_sessionRequest=reply;
    emit stateChanged();
    const auto generation=m_grantGeneration;
    const auto viewer=m_viewerFid;
    connect(reply,&QNetworkReply::finished,this,[this,reply,generation,viewer] {
        // An obsolete request can never adopt a new viewer/session.
        if (m_sessionRequest != reply) {
            reply->deleteLater();
            return;
        }
        m_sessionRequest.clear();
        emit stateChanged();
        const auto status=reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        // A previous account-session GET may be cancelled when a freshly
        // verified recovery bearer arrives. Do not read a closed reply:
        // QNetworkReply::abort() can synchronously emit finished() on Qt backends.
        const auto bytes=status==200 && reply->isReadable()
            && reply->bytesAvailable()<8192 ? readOpenReply(reply) : QByteArray{};
        reply->deleteLater();
        if(generation!=m_grantGeneration || viewer!=m_viewerFid) return;
        if (status != 200) {
            if (status == 401 && m_accountProofSigner && !m_accountProofAttempted)
                beginSignedAccountSession();
            else {
                m_accountProofError = status == 0 || status >= 500
                    ? QStringLiteral("account_service_unavailable")
                    : status == 401 && !m_accountProofSigner
                      ? QStringLiteral("account_signer_unavailable")
                      : QStringLiteral("account_session_unavailable");
                emit stateChanged();
            }
            return;
        }
        const auto doc=QJsonDocument::fromJson(bytes);
        if(!doc.isObject())return;
        const auto data=doc.object();
        const auto csrf=data.value(QStringLiteral("csrf_token")).toString().toUtf8();
        if(!genycaster::identity::matchesAccountSessionPrincipal(data, viewer, m_issuerUrl, m_viewerNetwork)
            || csrf.size()!=43)return;
        // A successful Set-Cookie response is not proof that a browser
        // actually retained an HttpOnly cookie (privacy policy or storage
        // restrictions may reject it). Require a same-origin GET roundtrip.
        m_cloudSessionVerified=false;
        m_cloudCsrf.clear();
        emit stateChanged();
        restoreAccountSession();
    });
}

QString OpenProofConnectionsController::pushIntentKey() const
{
    return m_viewerFid?QStringLiteral("notifications/push/v1/%1/%2").arg(m_viewerNetwork).arg(m_viewerFid):QString{};
}

bool OpenProofConnectionsController::pushDesiredEnabled() const
{
    return !pushIntentKey().isEmpty() && (!m_settings || m_settings->value(pushIntentKey()+QStringLiteral("/enabled"),true).toBool());
}

QVariantMap OpenProofConnectionsController::pushPreferences() const
{
    auto result=m_pushPreferences;
    result.insert(QStringLiteral("desiredEnabled"),pushDesiredEnabled());
    return result;
}

QStringList OpenProofConnectionsController::preferredPushKinds() const
{
    const QStringList defaults{QStringLiteral("reply"),QStringLiteral("mention"),QStringLiteral("reaction"),
        QStringLiteral("recast"),QStringLiteral("follow"),QStringLiteral("quote"),QStringLiteral("buzz")};
    const auto stored=m_settings?m_settings->value(pushIntentKey()+QStringLiteral("/kinds"),defaults).toStringList():defaults;
    QStringList valid;
    for(const auto& kind:stored)if(defaults.contains(kind)&&!valid.contains(kind))valid.append(kind);
    return valid.isEmpty()?defaults:valid;
}

void OpenProofConnectionsController::refreshPushPreferences()
{
    if(!m_viewerFid||!m_cloudSessionVerified||!m_cloudDeviceVerified||!m_pushOperation.isEmpty())return;
    if(!pushDesiredEnabled()&&m_pushLastRefreshAt>0&&m_pushPreferences.contains(QStringLiteral("registered"))&&
        !m_pushPreferences.value(QStringLiteral("registered")).toBool()&&m_pushPreferences.value(QStringLiteral("error")).toString().isEmpty())return;
    const auto now=QDateTime::currentMSecsSinceEpoch();
    if(m_pushLastRefreshAt>0&&now>=m_pushLastRefreshAt&&now-m_pushLastRefreshAt<300'000)return;
    m_pushLastRefreshAt=now;
    startPushOperation(pushDesiredEnabled()?QStringLiteral("refresh"):QStringLiteral("disable"));
}
void OpenProofConnectionsController::retryPushPreferences()
{
    m_pushLastRefreshAt=0;
    refreshPushPreferences();
}
void OpenProofConnectionsController::drainPushDeferredAction()
{
    if(!m_pushOperation.isEmpty()||m_pushDeferredAction.isEmpty())return;
    const auto action=std::exchange(m_pushDeferredAction,QString{});
    const auto kinds=std::exchange(m_pushDeferredKinds,QStringList{});
    if(pushDesiredEnabled())startPushOperation(action,kinds);
    if(m_pushOperation.isEmpty()){
        m_pushPreferences.insert(QStringLiteral("busy"),false);
        emit pushPreferencesChanged();
    }
}

void OpenProofConnectionsController::setPushEnabled(bool enabled)
{
    if(pushIntentKey().isEmpty()||!m_settings||(enabled&&!m_pushOperation.isEmpty()&&m_pushOperation!=QStringLiteral("refresh")))return;
    if(m_settings){
        m_settings->setValue(pushIntentKey()+QStringLiteral("/enabled"),enabled);
        m_settings->sync();
    }
    m_pushAutoAttemptAt=0;
    if(!enabled){
        // Retire local delivery immediately, even during a pending enrollment
        // or when offline. The next verified refresh also retires remote state.
        clearPushPreferences();
        startPushOperation(QStringLiteral("disable"));
        return;
    }
    emit pushPreferencesChanged();
    if(m_pushPreferences.value(QStringLiteral("available")).toBool())
        startPushOperation(QStringLiteral("enable"),preferredPushKinds());
    else retryPushPreferences();
}

void OpenProofConnectionsController::setPushKinds(const QStringList& kinds)
{
    if(kinds.isEmpty()||!pushDesiredEnabled()||!m_pushPreferences.value(QStringLiteral("enabled")).toBool()||(!m_pushOperation.isEmpty()&&m_pushOperation!=QStringLiteral("refresh")))return;
    startPushOperation(QStringLiteral("preferences"),kinds);
}

void OpenProofConnectionsController::setPushPreview(bool enabled)
{
    if((enabled&&!m_pushPreferences.value(QStringLiteral("previewSupported")).toBool())||
       !m_pushPreferences.value(QStringLiteral("enabled")).toBool()||(!m_pushOperation.isEmpty()&&m_pushOperation!=QStringLiteral("refresh")))return;
    startPushOperation(QStringLiteral("preview"),{enabled?QStringLiteral("on"):QStringLiteral("off")});
}

void OpenProofConnectionsController::setPushSource(const QString& source)
{
    const auto available=m_pushPreferences.value(QStringLiteral("sources")).toList();
    if(!pushDesiredEnabled()||!m_pushPreferences.value(QStringLiteral("enabled")).toBool()||
        (!m_pushOperation.isEmpty()&&m_pushOperation!=QStringLiteral("refresh"))||available.isEmpty()||
        (source!=QStringLiteral("all")&&!available.contains(QVariant(source))))return;
    if(source==m_pushPreferences.value(QStringLiteral("source"),QStringLiteral("all")).toString())return;
    startPushOperation(QStringLiteral("source"),{source});
}

void OpenProofConnectionsController::reconcilePushIntent()
{
    if(!m_pushOperation.isEmpty()||!m_pushPreferences.value(QStringLiteral("available")).toBool())return;
    const bool registered=m_pushPreferences.value(QStringLiteral("registered")).toBool();
    if(!pushDesiredEnabled()){
        if(registered||!m_pushSubscriptionId.isEmpty()||m_pushPreferences.value(QStringLiteral("remoteRegistered")).toBool())
            startPushOperation(QStringLiteral("disable"));
        return;
    }
    if(m_pushPreferences.value(QStringLiteral("enabled")).toBool())return;
    // A previously granted OS permission permits best-effort automatic
    // enrollment. Never request new browser permission without a gesture.
#if defined(Q_OS_WASM) || defined(GENYCASTER_NATIVE_PUSH)
    if(registered)return;
#if defined(Q_OS_WASM)
    if(m_pushPreferences.value(QStringLiteral("permission")).toString()!=QStringLiteral("granted"))return;
#else
    if(!NativePushBridge::permitted())return;
#endif
    const auto now=QDateTime::currentMSecsSinceEpoch();
    if(m_pushAutoAttemptAt>0&&now-m_pushAutoAttemptAt<60000)return;
    m_pushAutoAttemptAt=now;
    startPushOperation(QStringLiteral("auto-enable"),preferredPushKinds());
#endif
}

void OpenProofConnectionsController::pushCloudRequest(const QString& path, const QString& verb,
    const QJsonObject& body, std::function<void(int,const QJsonObject&)> done)
{
    if(!m_viewerFid || !m_cloudSessionVerified || !m_cloudDeviceVerified ||
       !trustedHttpsEndpoint(m_cloudUrl) || m_pushRequest) {
        done(0,{});return;
    }
    QUrl url=m_cloudUrl;
    const QUrl relative{path};
    url.setPath(QStringLiteral("/api/v1/cloud/push/")+relative.path());
    url.setQuery(relative.query(QUrl::FullyEncoded),QUrl::StrictMode);
    QNetworkRequest req{url};
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,QNetworkRequest::ManualRedirectPolicy);
    req.setTransferTimeout(12'000);
    req.setRawHeader("Accept","application/json");
    authorizeCloudRequest(req);
    QNetworkReply* reply=nullptr;
    if(verb==QStringLiteral("POST")) {
        req.setHeader(QNetworkRequest::ContentTypeHeader,QStringLiteral("application/json"));
        reply=m_network.post(req,QJsonDocument(body).toJson(QJsonDocument::Compact));
    }else if(verb==QStringLiteral("DELETE"))reply=m_network.deleteResource(req);
    else reply=m_network.get(req);
    m_pushRequest=reply;
    const auto serial=m_pushSerial;
    connect(reply,&QNetworkReply::finished,this,[this,reply,serial,done=std::move(done)]{
        if(m_pushRequest==reply)m_pushRequest=nullptr;
        const auto status=reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto bytes=reply->read(8193);
        reply->deleteLater();
        if(serial!=m_pushSerial)return;
        if(!m_cloudSessionVerified || !m_cloudDeviceVerified){
            finishNativePush(QStringLiteral("unavailable"));
            return;
        }
        done(status,bytes.size()<=8192?QJsonDocument::fromJson(bytes).object():QJsonObject{});
    });
}

void OpenProofConnectionsController::finishNativePush(const QString& error)
{
#if defined(GENYCASTER_NATIVE_PUSH)
    NativePushBridge::cancelAcquisition();
    if(m_nativePush && m_nativePush->eventDriven())m_pushPoll.stop();
#endif
    m_pushChallengeId.clear();
    m_pushPendingRegistration.fill('\0');
    m_pushPendingRegistration.clear();
    const bool silentRefresh=m_pushOperation==QStringLiteral("refresh")&&m_pushPreferences.value(QStringLiteral("enabled")).toBool();
    m_pushOperation.clear();
    m_pushPreferences.insert(QStringLiteral("busy"),!m_pushDeferredAction.isEmpty());
    // Background failures must not replace the last confirmed delivery state.
    if(silentRefresh&&!error.isEmpty())
        m_pushPreferences.insert(QStringLiteral("refreshError"),error);
    else {
        m_pushPreferences.remove(QStringLiteral("refreshError"));
        m_pushPreferences.insert(QStringLiteral("error"),error);
    }
    emit pushPreferencesChanged();
    QTimer::singleShot(0,this,&OpenProofConnectionsController::drainPushDeferredAction);
#if defined(GENYCASTER_NATIVE_PUSH)
    // Drain a receipt or rotation that arrived while a request was running.
    QTimer::singleShot(0,this,[this]{
        if(m_pushOperation.isEmpty()&&m_pushRotationWake&&QGuiApplication::applicationState()==Qt::ApplicationActive){
            m_pushRotationWake=false;
            retryPushPreferences();
        }
        pollPushOperation();
    });
#endif
}

void OpenProofConnectionsController::startPushOperation(const QString& action, const QStringList& kinds)
{
    if(m_pushOperation==QStringLiteral("refresh")&&
        (action==QStringLiteral("enable")||action==QStringLiteral("preferences")||action==QStringLiteral("source")||action==QStringLiteral("preview"))){
        m_pushDeferredAction=action;
        m_pushDeferredKinds=kinds;
        m_pushPreferences.insert(QStringLiteral("busy"),true);
        emit pushPreferencesChanged();
        return;
    }
    [[maybe_unused]] const bool interactive=action!=QStringLiteral("activation")&&
        (action!=QStringLiteral("refresh")||!m_pushPreferences.value(QStringLiteral("enabled")).toBool());
#if defined(Q_OS_WASM)
    if (!m_viewerFid || !m_cloudSessionVerified || !m_cloudDeviceVerified || !m_pushOperation.isEmpty()) return;
    const auto verb=action.toUtf8(), network=m_viewerNetwork.toUtf8(), fid=QByteArray::number(m_viewerFid);
    const auto categories=QJsonDocument(QJsonArray::fromStringList(kinds)).toJson(QJsonDocument::Compact);
    const int started=EM_ASM_INT({
        return window.__genycasterPush?.start(UTF8ToString($0),UTF8ToString($1),UTF8ToString($2),
            JSON.parse(UTF8ToString($3))) ? 1 : 0;
    },verb.constData(),network.constData(),fid.constData(),categories.constData());
    if(!started)return;
    m_pushOperation=action;
    m_pushDeadline=QDateTime::currentMSecsSinceEpoch()+120'000;
    if(interactive){m_pushPreferences.insert(QStringLiteral("busy"),true);emit pushPreferencesChanged();}
    if(!m_pushPoll.isActive())m_pushPoll.start();
#elif defined(GENYCASTER_NATIVE_PUSH)
    if(!m_viewerFid || !m_cloudSessionVerified || !m_cloudDeviceVerified || !m_pushOperation.isEmpty())return;
    const bool supported=NativePushBridge::available();
    m_pushPreferences.insert(QStringLiteral("supported"),supported);
    if(!supported&&action!=QStringLiteral("disable")){m_pushPoll.stop();emit pushPreferencesChanged();return;}
    m_pushOperation=action;
    m_pushRequestedKinds=kinds;
    m_pushDeadline=QDateTime::currentMSecsSinceEpoch()+120'000;
    ++m_pushSerial;
    if(interactive){m_pushPreferences.insert(QStringLiteral("busy"),true);emit pushPreferencesChanged();}
    if(!m_pushPoll.isActive())m_pushPoll.start();
    if(action==QStringLiteral("refresh")) {
        pushCloudRequest(QStringLiteral("config"),QStringLiteral("GET"),{},[this](int status,const QJsonObject& body){
            if(status!=200){finishNativePush(QStringLiteral("unavailable"));return;}
            const bool available=body.value(QStringLiteral("transports")).toArray().contains(QJsonValue(NativePushBridge::transport()));
            m_pushPreferences.insert(QStringLiteral("available"),available);
            m_pushPreferences.insert(QStringLiteral("sources"),body.value(QStringLiteral("sources")).toArray().toVariantList());
#if defined(GENYCASTER_ANDROID_FCM) || defined(GENYCASTER_DESKTOP_SESSION_PUSH)
            m_pushPreferences.insert(QStringLiteral("previewSupported"),available&&body.value(QStringLiteral("preview")).toBool());
            m_pushPreferences.insert(QStringLiteral("previewEnabled"),NativePushBridge::previewEnabled());
#endif
            if(!available){finishNativePush(QStringLiteral("unavailable"));return;}
            pushCloudRequest(QStringLiteral("current?transport=")+NativePushBridge::transport(),QStringLiteral("GET"),{},[this](int code,const QJsonObject& result){
                if(code!=200){finishNativePush(QStringLiteral("unavailable"));return;}
                const auto sub=result.value(QStringLiteral("subscription")).toObject();
                m_pushSubscriptionId=sub.value(QStringLiteral("id")).toString();
                const auto local=NativePushBridge::binding();
                // A definitive server response that retired our subscription
                // invalidates the local gate as well. Network failure alone does not.
                if(!local.isEmpty()&&local!=m_pushSubscriptionId)NativePushBridge::clear();
                const bool allowed=NativePushBridge::permitted();
                const bool registered=!local.isEmpty()&&local==m_pushSubscriptionId;
#if defined(GENYCASTER_ANDROID_FCM) || defined(GENYCASTER_DESKTOP_SESSION_PUSH)
                m_pushPreferences.insert(QStringLiteral("previewEnabled"),registered&&NativePushBridge::previewEnabled());
#endif
#if defined(GENYCASTER_ANDROID_FCM)
                if(registered){
                    auto capability=sub.value(QStringLiteral("presentationCapability")).toString();
                    const auto origin=m_cloudUrl.adjusted(QUrl::RemovePath|QUrl::RemoveQuery|QUrl::RemoveFragment).toString();
                    if(!capability.isEmpty())static_cast<void>(NativePushBridge::setPresentation(local,capability,origin));
                    capability.fill(QChar{});
                }
#endif
                const bool enabled=allowed&&registered&&pushDesiredEnabled();
                m_pushPreferences.insert(QStringLiteral("registered"),registered);
                m_pushPreferences.insert(QStringLiteral("enabled"),enabled);
                m_pushPreferences.insert(QStringLiteral("permission"),allowed?QStringLiteral("granted"):QStringLiteral("default"));
                m_pushPreferences.insert(QStringLiteral("kinds"),sub.value(QStringLiteral("kinds")).toArray().toVariantList());
                m_pushPreferences.insert(QStringLiteral("source"),sub.value(QStringLiteral("source")).toString(QStringLiteral("all")));
                if(registered&&m_settings&&!m_settings->contains(pushIntentKey()+QStringLiteral("/kinds"))){
                    QStringList selected;
                    for(const auto& item:sub.value(QStringLiteral("kinds")).toArray())selected.append(item.toString());
                    if(!selected.isEmpty())m_settings->setValue(pushIntentKey()+QStringLiteral("/kinds"),selected);
                }
                finishNativePush();
#if defined(GENYCASTER_DESKTOP_SESSION_PUSH)
                if(enabled&&!NativePushBridge::ensureReceiver()){
                    m_pushPreferences.insert(QStringLiteral("enabled"),false);
                    m_pushPreferences.insert(QStringLiteral("error"),QStringLiteral("unavailable"));
                    emit pushPreferencesChanged();
                }
#endif
                if(!pushDesiredEnabled()){reconcilePushIntent();return;}
                if(!m_pushDeferredAction.isEmpty()){drainPushDeferredAction();return;}
                if(enabled&&NativePushBridge::rotationPending()){
                    QStringList selected;
                    for(const auto& item:sub.value(QStringLiteral("kinds")).toArray())selected.append(item.toString());
                    startPushOperation(QStringLiteral("preferences"),selected);
                }else reconcilePushIntent();
            });
        });
    }else if(action==QStringLiteral("preview")) {
#if defined(GENYCASTER_ANDROID_FCM) || defined(GENYCASTER_DESKTOP_SESSION_PUSH)
        const bool enabled=kinds==QStringList{QStringLiteral("on")};
        if(!enabled){
            if(!NativePushBridge::setPreview({}, {}, {})){finishNativePush(QStringLiteral("unavailable"));return;}
            m_pushPreferences.insert(QStringLiteral("previewEnabled"),false);
            emit pushPreferencesChanged();
        }
        pushCloudRequest(QStringLiteral("preview"),QStringLiteral("POST"),
            {{QStringLiteral("transport"),NativePushBridge::transport()},{QStringLiteral("enabled"),enabled}},
            [this,enabled](int status,const QJsonObject& body){
                bool ok=status==200&&body.value(QStringLiteral("enabled")).isBool()&&
                    body.value(QStringLiteral("enabled")).toBool()==enabled;
                if(ok&&enabled){
                    const auto id=body.value(QStringLiteral("id")).toString();
                    auto capability=body.value(QStringLiteral("capability")).toString();
                    const auto origin=m_cloudUrl.adjusted(QUrl::RemovePath|QUrl::RemoveQuery|QUrl::RemoveFragment).toString();
                    ok=!id.isEmpty()&&id==NativePushBridge::binding()&&
                        QRegularExpression(QStringLiteral("^[A-Za-z0-9_-]{43}$")).match(capability).hasMatch()&&
                        NativePushBridge::setPreview(id,capability,origin);
                    capability.fill(QChar{});
                    m_pushPreferences.insert(QStringLiteral("previewEnabled"),ok);
                }
                finishNativePush(ok?QString{}:QStringLiteral("unavailable"));
            });
#else
        finishNativePush(QStringLiteral("unavailable"));
#endif
    }else if(action==QStringLiteral("source")) {
        if(kinds.size()!=1){finishNativePush(QStringLiteral("unavailable"));return;}
        const auto source=kinds.first();
        pushCloudRequest(QStringLiteral("source"),QStringLiteral("POST"),
            QJsonObject{{QStringLiteral("transport"),NativePushBridge::transport()},{QStringLiteral("source"),source}},
            [this,source](int status,const QJsonObject& body){
                const bool ok=status==200&&body.value(QStringLiteral("source")).toString()==source;
                if(ok)m_pushPreferences.insert(QStringLiteral("source"),source);
                finishNativePush(ok?QString{}:QStringLiteral("unavailable"));
            });
    }else if(action==QStringLiteral("disable")) {
        if(!NativePushBridge::binding().isEmpty())NativePushBridge::clear();
        m_pushPreferences.insert(QStringLiteral("enabled"),false);
        m_pushPreferences.insert(QStringLiteral("registered"),false);
        const auto id=std::exchange(m_pushSubscriptionId,QString{});
        const auto revoke=[this](const QString& subscription){
            if(subscription.isEmpty()){finishNativePush();return;}
            pushCloudRequest(QStringLiteral("subscriptions?id=")+subscription,QStringLiteral("DELETE"),{},
                [this](int status,const QJsonObject&){finishNativePush(status==200?QString{}:QStringLiteral("unavailable"));});
        };
        if(!id.isEmpty()){revoke(id);return;}
        pushCloudRequest(QStringLiteral("current?transport=")+NativePushBridge::transport(),QStringLiteral("GET"),{},
            [this,revoke](int status,const QJsonObject& body){
                if(status!=200){finishNativePush(QStringLiteral("unavailable"));return;}
                revoke(body.value(QStringLiteral("subscription")).toObject().value(QStringLiteral("id")).toString());
            });
    }else if(action==QStringLiteral("enable")||action==QStringLiteral("auto-enable")||action==QStringLiteral("preferences")) {
        if(kinds.isEmpty()||!NativePushBridge::acquire(action==QStringLiteral("enable")))
            finishNativePush(QStringLiteral("registration_failed"));
#if defined(GENYCASTER_DESKTOP_SESSION_PUSH)
        else QTimer::singleShot(0,this,&OpenProofConnectionsController::pollPushOperation);
#endif
    }else finishNativePush();
#else
    Q_UNUSED(action);
    Q_UNUSED(kinds);
#endif
}

void OpenProofConnectionsController::pollPushOperation()
{
#if defined(Q_OS_WASM) || defined(GENYCASTER_NATIVE_PUSH)
    if(QGuiApplication::applicationState()!=Qt::ApplicationActive){m_pushPoll.stop();return;}
#endif
#if defined(Q_OS_WASM)
    if(!m_viewerFid || !m_cloudSessionVerified || !m_cloudDeviceVerified){m_pushPoll.stop();return;}
    if(m_pushOperation.isEmpty()) {
        if(EM_ASM_INT({return window.__genycasterPush?.hasActivation()?1:0;}))
            startPushOperation(QStringLiteral("activation"));
        return;
    }
    QByteArray buffer(4096,'\0');
    const int length=EM_ASM_INT({
        const result=window.__genycasterPush?.take()||'';
        const n=lengthBytesUTF8(result);
        if(n>0 && n<$1)stringToUTF8(result,$0,$1);
        return n<$1?n:0;
    },buffer.data(),buffer.size());
    if(length<=0 && QDateTime::currentMSecsSinceEpoch()<m_pushDeadline)return;
    const auto operation=std::exchange(m_pushOperation,QString{});
    const auto result=length>0?QJsonDocument::fromJson(buffer.left(length)).object():QJsonObject{};
    if(operation==QStringLiteral("activation")){
        m_pushPreferences.insert(QStringLiteral("busy"),false);
        emit pushPreferencesChanged();
        const auto target=result.value(QStringLiteral("activation")).toObject();
        if(!target.isEmpty())emit pushTargetRequested(target.value(QStringLiteral("kind")).toString(),target.value(QStringLiteral("id")).toString());
        return;
    }
    if(operation==QStringLiteral("refresh")&&result.value(QStringLiteral("error")).toString()==QStringLiteral("unavailable")&&m_pushPreferences.value(QStringLiteral("enabled")).toBool())
        m_pushPreferences.insert(QStringLiteral("refreshError"),QStringLiteral("unavailable"));
    else if(!result.isEmpty())m_pushPreferences=result.toVariantMap();
    else m_pushPreferences.insert(QStringLiteral("error"),QStringLiteral("unavailable"));
    m_pushPreferences.insert(QStringLiteral("busy"),false);
    if((operation==QStringLiteral("enable")||operation==QStringLiteral("auto-enable")||operation==QStringLiteral("preferences")||
        (operation==QStringLiteral("refresh")&&m_settings&&!m_settings->contains(pushIntentKey()+QStringLiteral("/kinds"))))
        &&m_pushPreferences.value(QStringLiteral("enabled")).toBool()&&m_settings){
        QStringList selected;
        for(const auto& item:result.value(QStringLiteral("kinds")).toArray())selected.append(item.toString());
        if(!selected.isEmpty())m_settings->setValue(pushIntentKey()+QStringLiteral("/kinds"),selected);
    }
    emit pushPreferencesChanged();
    if(operation==QStringLiteral("refresh")){drainPushDeferredAction();reconcilePushIntent();}
#elif defined(GENYCASTER_NATIVE_PUSH)
    if(!m_viewerFid || !m_cloudSessionVerified || !m_cloudDeviceVerified){m_pushPoll.stop();return;}
    if(m_pushRequest)return;
    if(m_pushOperation.isEmpty()) {
        const auto receipt=QJsonDocument::fromJson(NativePushBridge::takeActivation().toUtf8()).object();
        if(!receipt.isEmpty()) {
            const auto id=receipt.value(QStringLiteral("subscriptionId")).toString();
            const auto event=receipt.value(QStringLiteral("eventId")).toString();
            static const QRegularExpression uuid{QStringLiteral("^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$")};
            static const QRegularExpression eventFormat{QStringLiteral("^[A-Za-z0-9:_-]{1,192}$")};
            if(uuid.match(id).hasMatch()&&eventFormat.match(event).hasMatch()){
                m_pushOperation=QStringLiteral("activation");
                QUrlQuery query;query.addQueryItem(QStringLiteral("id"),id);query.addQueryItem(QStringLiteral("event"),event);
                pushCloudRequest(QStringLiteral("target?")+query.toString(QUrl::FullyEncoded),QStringLiteral("GET"),{},
                    [this](int status,const QJsonObject& data){
                        const auto target=data.value(QStringLiteral("target")).toObject();
                        finishNativePush();
                        if(status==200)emit pushTargetRequested(target.value(QStringLiteral("kind")).toString(),target.value(QStringLiteral("id")).toString());
                        else emit pushTargetRequested(QStringLiteral("inbox"),{});
                    });
            }else emit pushTargetRequested(QStringLiteral("inbox"),{});
        }
        return;
    }
    if(m_pushOperation!=QStringLiteral("enable")&&m_pushOperation!=QStringLiteral("auto-enable")&&m_pushOperation!=QStringLiteral("preferences"))return;
    if(!m_pushChallengeId.isEmpty()){
        if(QDateTime::currentMSecsSinceEpoch()>=m_pushDeadline){finishNativePush(QStringLiteral("registration_failed"));return;}
        const auto secret=NativePushBridge::takeProof(m_pushChallengeId);
        if(secret.isEmpty())return;
        const auto subscription=QJsonDocument::fromJson(m_pushPendingRegistration).object();
        const QJsonObject body{{QStringLiteral("id"),m_pushChallengeId},{QStringLiteral("secret"),secret},{QStringLiteral("subscription"),subscription}};
        m_pushChallengeId.clear();
        pushCloudRequest(QStringLiteral("confirm"),QStringLiteral("POST"),body,
            [this](int status,const QJsonObject& result){finishPushRegistration(status,result);});
        return;
    }
    const auto raw=NativePushBridge::takeToken();
    if(raw.isEmpty()){
        if(QDateTime::currentMSecsSinceEpoch()>=m_pushDeadline)finishNativePush(QStringLiteral("registration_failed"));
        return;
    }
    const auto data=QJsonDocument::fromJson(raw.toUtf8()).object();
    const auto endpoint=data.value(QStringLiteral("endpoint")).toString();
    if(endpoint.isEmpty()){
        if(data.value(QStringLiteral("permission")).toString()==QStringLiteral("denied"))
            m_pushPreferences.insert(QStringLiteral("permission"),QStringLiteral("denied"));
        finishNativePush(QStringLiteral("registration_failed"));return;
    }
    const QJsonObject subscription{{QStringLiteral("transport"),NativePushBridge::transport()},
        {QStringLiteral("endpoint"),endpoint},{QStringLiteral("kinds"),QJsonArray::fromStringList(m_pushRequestedKinds)}};
    m_pushPendingRegistration=QJsonDocument(subscription).toJson(QJsonDocument::Compact);
    pushCloudRequest(QStringLiteral("subscriptions"),QStringLiteral("POST"),subscription,
        [this](int status,const QJsonObject& result){finishPushRegistration(status,result);});
#endif
}

void OpenProofConnectionsController::finishPushRegistration(int status,const QJsonObject& result)
{
#if defined(GENYCASTER_NATIVE_PUSH)
    if(status==202) {
        static const QRegularExpression uuid{QStringLiteral("^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$")};
        const auto id=result.value(QStringLiteral("challengeId")).toString();
        if(uuid.match(id).hasMatch()){
            m_pushChallengeId=id;
            m_pushDeadline=QDateTime::currentMSecsSinceEpoch()+65'000;
            return;
        }
    }
    const auto id=result.value(QStringLiteral("id")).toString();
    const bool bound=status==200&&!id.isEmpty()&&NativePushBridge::bind(id);
    if(bound){
        m_pushSubscriptionId=id;
#if defined(GENYCASTER_ANDROID_FCM) || defined(GENYCASTER_DESKTOP_SESSION_PUSH)
        m_pushPreferences.insert(QStringLiteral("previewEnabled"),NativePushBridge::previewEnabled());
#endif
        m_pushPreferences.insert(QStringLiteral("enabled"),true);
        m_pushPreferences.insert(QStringLiteral("registered"),true);
        m_pushPreferences.insert(QStringLiteral("permission"),QStringLiteral("granted"));
        m_pushPreferences.insert(QStringLiteral("kinds"),m_pushRequestedKinds);
        if(m_settings)m_settings->setValue(pushIntentKey()+QStringLiteral("/kinds"),m_pushRequestedKinds);
    }
    finishNativePush(bound?QString{}:QStringLiteral("registration_failed"));
    if(bound)retryPushPreferences();
#else
    Q_UNUSED(status);
    Q_UNUSED(result);
#endif
}

void OpenProofConnectionsController::clearPushPreferences()
{
    m_pushPoll.stop();
    ++m_pushSerial;
    cancelNetworkReply(m_pushRequest,this);
    m_pushSubscriptionId.clear();
    m_pushChallengeId.clear();
    m_pushPendingRegistration.fill('\0');
    m_pushPendingRegistration.clear();
    m_pushOperation.clear();
    m_pushPreferences.clear();
    m_pushAutoAttemptAt=0;
    m_pushLastRefreshAt=0;
    m_pushDeferredAction.clear();
    m_pushDeferredKinds.clear();
#if defined(Q_OS_WASM)
    if(m_viewerFid)EM_ASM({window.__genycasterPush?.clear();});
#elif defined(GENYCASTER_NATIVE_PUSH)
    m_pushRotationWake=false;
    if(m_viewerFid)NativePushBridge::clear();
#endif
    emit pushPreferencesChanged();
}

void OpenProofConnectionsController::acceptBrowserAccountSession(
    const qulonglong fid, QByteArray csrf, const bool deviceBound)
{
    static const QRegularExpression csrfFormat{
        QStringLiteral("^[A-Za-z0-9_-]{43}$")};
    if(!fid || fid!=m_viewerFid || !csrfFormat.match(
            QString::fromLatin1(csrf)).hasMatch()) {
        csrf.fill('\0');
        return;
    }
    // The browser only emits this after a verified signed challenge AND a
    // same-origin GET that proves the HttpOnly cookie was actually stored.
    m_cloudSessionVerified=true;
    m_cloudDeviceVerified=deviceBound;
    m_cloudCsrf=std::move(csrf);
#if defined(Q_OS_WASM)
    if(deviceBound) {
        refreshPushPreferences();
        if(!m_pushPoll.isActive())m_pushPoll.start();
    }
#endif
    m_accountProofError.clear();
    fetchTopics();
    refreshBookmarkCollections();
    m_bookmarkPoll.start();
    publishPortableConnectionLabels();
    if(!m_portableConnectionsRequest)refreshAccountConnectionsSnapshot();
    fetchStreak();
    fetchStreakPreferences();
    emit stateChanged();
    fetchProEntitlements(false);
    if(m_cloudServiceAvailable) {
        pumpBookmarkChanges();
        pumpNotificationSeenAt();
        pumpDraftChanges();
        pumpTopicWrites();
        pumpStreakWrites();
    } else checkCloudService();
}

void OpenProofConnectionsController::reportBrowserAccountSessionFailure(
    const qulonglong fid, const QString& error)
{
    if (!fid || fid != m_viewerFid || m_cloudSessionVerified
        || m_sessionRevoking) return;
    // Browser exceptions are untrusted. Surface only known, fixed statuses;
    // never pass browser messages, FIDs, cookies or CSRF tokens into QML.
    m_accountProofError = error.contains(
        QStringLiteral("No registered browser signer"))
        ? QStringLiteral("account_signer_unavailable")
        : QStringLiteral("account_session_unavailable");
    emit stateChanged();
}

void OpenProofConnectionsController::revokeAccountSession()
{
    if(!m_viewerFid || !m_cloudSessionVerified || m_cloudCsrf.isEmpty()
        || !trustedHttpsEndpoint(m_cloudUrl))return;
    QUrl url=m_cloudUrl;
    url.setPath(QStringLiteral("/api/v1/cloud/session"));
    auto request=QNetworkRequest{url};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(9'000);
    request.setRawHeader("Accept","application/json");
    request.setRawHeader("X-Genycaster-CSRF",m_cloudCsrf);
    m_sessionRevoking=true;
    auto* reply=m_network.deleteResource(request);
    connect(reply,&QNetworkReply::finished,this,[this,reply] {
        reply->deleteLater();
        m_sessionRevoking=false;
        // Never allow an old account's late cookie clear to race a newly
        // verified account's Set-Cookie response during account switching.
        if(!m_viewerFid)return;
        if(m_verified && !m_accountBearer.isEmpty())bootstrapAccountSession();
        else restoreAccountSession();
    });
}

void OpenProofConnectionsController::checkCloudService()
{
    if (m_cloudProbe || !trustedHttpsEndpoint(m_cloudUrl)
        || m_cloudUrl.path() != QStringLiteral("/api/v1/cloud/profile_extras")) return;
    QUrl probe = m_cloudUrl;
    probe.setPath(QStringLiteral("/api/v1/cloud/app_updates"));
    auto request = QNetworkRequest{probe};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(6'000);
    request.setRawHeader("Accept", "application/json");
    auto* reply = m_network.get(request);
    m_cloudProbe = reply;
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        if (m_cloudProbe == reply) m_cloudProbe = nullptr;
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto payload = reply->bytesAvailable() <= 12 * 1024
            ? readOpenReply(reply) : QByteArray{};
        reply->deleteLater();
        const auto doc = QJsonDocument::fromJson(payload);
        // Production SPA fallbacks can return HTTP 200 with HTML. Never
        // mistake that for a configured, healthy cloud JSON API.
        m_cloudServiceAvailable = status == 200 && doc.isObject()
            && doc.object().value(QStringLiteral("items")).isArray();
        emit cloudStateChanged();
        if (m_cloudServiceAvailable && cloudAuthorizationReady()) {
            m_bookmarkPoll.start();
            reconcileLinkedIn();
            refreshAccountConnectionsSnapshot();
            pumpBookmarkChanges();
            pumpDraftChanges();
            pumpTopicWrites();
            pumpStreakWrites();
            // Rehydration may have raced the initial account view. Retry a
            // missing server snapshot on the normal account-data poll.
            if ((!m_streakFetchedAtMs ||
                 QDateTime::currentMSecsSinceEpoch()-m_streakFetchedAtMs > 120'000)
                && !m_streakRead && !m_streakWrite)
                fetchStreak();
        }
    });
}

QString OpenProofConnectionsController::bookmarkStorageKey() const
{
    if (!m_viewerFid) return {};
    return QStringLiteral("genycaster/bookmark-service/fid_%1").arg(m_viewerFid);
}

void OpenProofConnectionsController::recordBookmarkMutation(
    const QString& castId, const bool deleted, const QVariantMap& snapshot)
{
    if (!m_settings || !m_viewerFid) return;
    static const QRegularExpression valid{
        QStringLiteral("^0x[0-9a-fA-F]{40}$")};
    if (!valid.match(castId).hasMatch()) return;
    const auto priority=std::clamp(snapshot.value(QStringLiteral("priority")).toInt(),0,2);
    QVariantMap preview;
    if(!deleted) {
        for(const auto& key : {QStringLiteral("authorFid"),QStringLiteral("author"),
            QStringLiteral("username"),QStringLiteral("displayName"),
            QStringLiteral("avatarUrl"),QStringLiteral("createdAtMs"),
            QStringLiteral("text")}) {
            if(snapshot.contains(key))preview.insert(key,snapshot.value(key));
        }
        const QString image=preview.value(QStringLiteral("avatarUrl")).toString();
        if(!image.isEmpty() && (!image.startsWith(QStringLiteral("https://"))
                               || image.size()>512))
            preview.remove(QStringLiteral("avatarUrl"));
    }
    const QVariantMap item{
        {QStringLiteral("cast_hash"), castId.toLower()},
        {QStringLiteral("is_deleted"), deleted},
        {QStringLiteral("priority"), deleted ? 0 : priority},
        {QStringLiteral("preview"), preview.isEmpty() ? QVariant{} : QVariant{preview}},
        {QStringLiteral("mutation_id"), QUuid::createUuid().toString(QUuid::WithoutBraces)}
    };
    m_bookmarkOutbox.push_back(item);
    m_bookmarkError.clear();
    m_settings->setValue(bookmarkStorageKey() + QStringLiteral("/outbox"), m_bookmarkOutbox);
    m_settings->sync();
    emit cloudStateChanged();
#if defined(Q_OS_WASM)
    EM_ASM({ Module.genycasterSyncBrowserData?.().catch(function() {}); });
#endif
    pumpBookmarkChanges();
}

void OpenProofConnectionsController::migrateLocalBookmarks(const QStringList& ids)
{
    if (!m_settings || !m_viewerFid
        || !m_cloudServiceAvailable || !cloudAuthorizationReady()) return;
    const QString key=bookmarkStorageKey() + QStringLiteral("/migrated");
    if (m_settings->value(key).toBool()) return;
    if (m_legacyBookmarksPending) return;
    // Never blindly upload old device bookmarks: another device might have
    // deleted one already. First replay *all* server receipts, including
    // tombstones, then enqueue only hashes unseen by the service.
    m_legacyBookmarksPending=true;
    m_legacyBookmarkCandidates=ids;
    m_bookmarkHistoryKeys.clear();
    m_bookmarkCursor=QStringLiteral("0");
    pumpBookmarkChanges();
}

void OpenProofConnectionsController::pumpBookmarkChanges()
{
    if (!m_settings || !m_viewerFid
        || !cloudAuthorizationReady() || !m_cloudServiceAvailable
        || m_cloudRequest || !trustedHttpsEndpoint(m_cloudUrl)) return;
    QUrl url=m_cloudUrl;
    url.setPath(QStringLiteral("/api/v1/cloud/bookmarks"));
    const bool uploading=!m_bookmarkOutbox.isEmpty();
    const QString fromCursor=uploading ? QString{} : m_bookmarkCursor;
    if (!uploading) {
        QUrlQuery query;
        query.addQueryItem(QStringLiteral("since"),m_bookmarkCursor);
        url.setQuery(query);
    }
    auto request=QNetworkRequest{url};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(9'000);
    request.setRawHeader("Accept","application/json");
    authorizeCloudRequest(request);
    QVariantMap pending;
    QNetworkReply* reply{};
    if (uploading) {
        pending=m_bookmarkOutbox.constFirst().toMap();
        request.setHeader(QNetworkRequest::ContentTypeHeader,
                          QStringLiteral("application/json"));
        reply=m_network.put(request,
              QJsonDocument{QJsonObject::fromVariantMap(pending)}.toJson(QJsonDocument::Compact));
    } else {
        reply=m_network.get(request);
    }
    m_cloudRequest=reply;
    const auto generation=m_grantGeneration;
    const auto viewer=m_viewerFid;
    connect(reply,&QNetworkReply::finished,this,
            [this,reply,generation,viewer,uploading,pending,fromCursor] {
        if (m_cloudRequest==reply) m_cloudRequest=nullptr;
        const int status=reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto bytes=reply->bytesAvailable() <= 100 * 1024
            ? readOpenReply(reply) : QByteArray{};
        reply->deleteLater();
        if (generation!=m_grantGeneration || viewer!=m_viewerFid) return;
        if (status!=200) {
            // A rejected preview used to block the entire durable queue
            // forever. Retry its original toggle without optional artwork;
            // retain the canonical hash, priority and idempotency key.
            if (uploading && (status==400 || status==413) &&
                    !m_bookmarkOutbox.isEmpty() &&
                    m_bookmarkOutbox.constFirst().toMap().value(
                        QStringLiteral("mutation_id"))==pending.value(
                        QStringLiteral("mutation_id"))) {
                auto first=m_bookmarkOutbox.first().toMap();
                if (first.value(QStringLiteral("preview")).isValid() &&
                    !first.value(QStringLiteral("preview")).isNull()) {
                    first.remove(QStringLiteral("preview"));
                    m_bookmarkOutbox[0]=first;
                    m_settings->setValue(bookmarkStorageKey()+
                        QStringLiteral("/outbox"),m_bookmarkOutbox);
                    m_settings->sync();
                    QMetaObject::invokeMethod(this,[this]{pumpBookmarkChanges();},
                                              Qt::QueuedConnection);
                    return;
                }
            }
            m_bookmarkError=(status==401 || status==403)
                ? QStringLiteral("Bookmark account authorization expired. Your changes are saved on this device.")
                : (status==400 || status==413)
                ? QStringLiteral("A saved cast was rejected by the account API; its local copy is preserved.")
                : QStringLiteral("Cannot update bookmarks on the account server. Changes are kept locally.");
            emit cloudStateChanged();
            return; // Never discard an unacknowledged bookmark mutation.
        }
        m_bookmarkError.clear();
        emit cloudStateChanged();
        const auto json=QJsonDocument::fromJson(bytes);
        if (!json.isObject()) return;
        if (uploading) {
            if (!json.object().value(QStringLiteral("item")).isObject()
                || m_bookmarkOutbox.isEmpty()
                || m_bookmarkOutbox.constFirst().toMap()
                     .value(QStringLiteral("mutation_id"))!=pending.value(QStringLiteral("mutation_id")))
                return;
            m_bookmarkOutbox.removeFirst();
            emit cloudStateChanged();
            m_settings->setValue(bookmarkStorageKey()+QStringLiteral("/outbox"),m_bookmarkOutbox);
            m_settings->sync();
#if defined(Q_OS_WASM)
            EM_ASM({ Module.genycasterSyncBrowserData?.().catch(function() {}); });
#endif
            QMetaObject::invokeMethod(this,[this] { pumpBookmarkChanges(); },
                                      Qt::QueuedConnection);
        } else {
            const auto items=json.object().value(QStringLiteral("items"));
            const QString next=json.object().value(QStringLiteral("next_cursor")).toString();
            static const QRegularExpression cursorFormat{
                QStringLiteral("^(0|[1-9][0-9]{0,17})$")};
            if (!items.isArray() || !cursorFormat.match(next).hasMatch()) return;
            if (m_legacyBookmarksPending && fromCursor!=QStringLiteral("0")
                && m_bookmarkHistoryKeys.isEmpty()) {
                // Initial legacy reconciliation began while another cursor
                // request was in flight. Restart from zero, not from an
                // incomplete tail that could miss older deletion receipts.
                QMetaObject::invokeMethod(this,[this]{pumpBookmarkChanges();},
                                          Qt::QueuedConnection);
                return;
            }
            QVariantList changes{};
            // A GET may have started before a local toggle. Its server-side
            // deletion/addition receipt is then older than our queued edit.
            // Never replay it over the optimistic bookmark state. Advance
            // the cursor normally; the outbox later commits the newer edit.
            QSet<QString> pendingHashes;
            for (const auto& outboxEntry : std::as_const(m_bookmarkOutbox))
                pendingHashes.insert(outboxEntry.toMap()
                    .value(QStringLiteral("cast_hash")).toString().toLower());
            for (const auto& value : items.toArray()) {
                if (!value.isObject()) continue;
                const QVariantMap change=value.toObject().toVariantMap();
                const QString hash=change.value(QStringLiteral("cast_hash"))
                    .toString().toLower();
                if (m_legacyBookmarksPending)
                    m_bookmarkHistoryKeys.insert(hash);
                if (pendingHashes.contains(hash)) continue;
                changes.push_back(change);
            }
            // Synchronously update the per-account local reading list before
            // advancing the cursor; a crash can replay but cannot lose rows.
            emit cloudBookmarkChangesReceived(changes);
            const QString previous=m_bookmarkCursor;
            m_bookmarkCursor=next;
            if (next!=previous) {
                m_settings->setValue(bookmarkStorageKey()+QStringLiteral("/cursor"),next);
                m_settings->sync();
#if defined(Q_OS_WASM)
                EM_ASM({ Module.genycasterSyncBrowserData?.().catch(function() {}); });
#endif
            }
            if (items.toArray().size()>=200 && next!=previous) {
                QMetaObject::invokeMethod(this,[this] { pumpBookmarkChanges(); },
                                          Qt::QueuedConnection);
                return;
            }
            if (m_legacyBookmarksPending) {
                static const QRegularExpression validHash{
                    QStringLiteral("^0x[0-9a-f]{40}$")};
                for (const auto& original : std::as_const(m_legacyBookmarkCandidates)) {
                    const QString hash=original.toLower();
                    if (!validHash.match(hash).hasMatch()
                        || m_bookmarkHistoryKeys.contains(hash)) continue;
                    bool queued=false;
                    for (const auto& pendingValue : std::as_const(m_bookmarkOutbox)) {
                        if (pendingValue.toMap().value(QStringLiteral("cast_hash"))
                                .toString()==hash) { queued=true; break; }
                    }
                    if (!queued) m_bookmarkOutbox.push_back(QVariantMap{
                        {QStringLiteral("cast_hash"),hash},
                        {QStringLiteral("is_deleted"),false},
                        {QStringLiteral("mutation_id"),
                         QUuid::createUuid().toString(QUuid::WithoutBraces)}
                    });
                }
                m_legacyBookmarksPending=false;
                m_legacyBookmarkCandidates.clear();
                m_bookmarkHistoryKeys.clear();
                m_settings->setValue(bookmarkStorageKey()+QStringLiteral("/migrated"),true);
                m_settings->setValue(bookmarkStorageKey()+QStringLiteral("/outbox"),m_bookmarkOutbox);
                m_settings->sync();
#if defined(Q_OS_WASM)
                EM_ASM({ Module.genycasterSyncBrowserData?.().catch(function() {}); });
#endif
            }
            if (!m_bookmarkOutbox.isEmpty())
                QMetaObject::invokeMethod(this,[this] { pumpBookmarkChanges(); },
                                          Qt::QueuedConnection);
            else
                QMetaObject::invokeMethod(this,[this] { pumpNotificationSeenAt(); },
                                          Qt::QueuedConnection);
        }
    });
}

void OpenProofConnectionsController::recordNotificationSeenAt(
    const qulonglong fid, const qlonglong observedAtMs)
{
    if (!m_settings || !m_viewerFid || fid != m_viewerFid
        || observedAtMs <= m_notificationSeenAtMs) return;
    m_notificationSeenAtMs=observedAtMs;
    m_settings->setValue(QStringLiteral("notifications/v2/seen_at/%1/%2").arg(m_viewerNetwork).arg(fid),
                         m_notificationSeenAtMs);
    m_settings->sync();
#if defined(Q_OS_WASM)
    EM_ASM({ Module.genycasterSyncBrowserData?.().catch(function() {}); });
#endif
    pumpNotificationSeenAt();
}

void OpenProofConnectionsController::pumpNotificationSeenAt(const bool upload)
{
    if (!m_viewerFid || !m_settings || !cloudAuthorizationReady()
        || !m_cloudServiceAvailable || m_cloudRequest
        || !trustedHttpsEndpoint(m_cloudUrl)) return;
    QUrl url=m_cloudUrl;
    url.setPath(QStringLiteral("/api/v1/cloud/notification_seen"));
    auto request=QNetworkRequest{url};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(9'000);
    request.setRawHeader("Accept","application/json");
    authorizeCloudRequest(request);
    const qlonglong uploadedAt=upload ? m_notificationSeenAtMs : 0;
    QNetworkReply* reply{};
    if (upload) {
        if (m_notificationSeenAtMs <= m_notificationRemoteAtMs) return;
        // Only the timestamp is submitted. The account API owns the
        // reserved record and atomically keeps the maximum across devices.
        const QJsonObject body{
            {QStringLiteral("seen_at_ms"),QString::number(uploadedAt)}
        };
        request.setHeader(QNetworkRequest::ContentTypeHeader,
                          QStringLiteral("application/json"));
        reply=m_network.put(request,QJsonDocument{body}.toJson(QJsonDocument::Compact));
    } else {
        reply=m_network.get(request);
    }
    m_cloudRequest=reply;
    const auto generation=m_grantGeneration;
    const auto viewer=m_viewerFid;
    connect(reply,&QNetworkReply::finished,this,
        [this,reply,generation,viewer,upload,uploadedAt] {
        if (m_cloudRequest==reply) m_cloudRequest=nullptr;
        const int status=reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto bytes=reply->bytesAvailable()<=64*1024
            ? readOpenReply(reply):QByteArray{};
        reply->deleteLater();
        if (generation!=m_grantGeneration || viewer!=m_viewerFid) return;
        if (status!=200) return;
        const auto doc=QJsonDocument::fromJson(bytes);
        if (!doc.isObject()) return;
        // Send millisecond integers as strings: no floating-point rounding
        // at the wire/SQL boundary, and no client-controlled account key.
        const QString raw=doc.object().value(QStringLiteral("seen_at_ms")).toString();
        static const QRegularExpression validStamp{
            QStringLiteral("^(0|[1-9][0-9]{0,15})$")};
        if (!validStamp.match(raw).hasMatch()) return;
        bool valid=false;
        const auto observed=raw.toLongLong(&valid);
        if (!valid || observed<0) return;
        m_notificationRemoteAtMs=observed;
        if (m_notificationRemoteAtMs>m_notificationSeenAtMs) {
            m_notificationSeenAtMs=m_notificationRemoteAtMs;
            m_settings->setValue(QStringLiteral("notifications/v2/seen_at/%1/%2").arg(m_viewerNetwork).arg(viewer),
                                 m_notificationSeenAtMs);
            m_settings->sync();
#if defined(Q_OS_WASM)
            EM_ASM({ Module.genycasterSyncBrowserData?.().catch(function() {}); });
#endif
            emit cloudNotificationSeenAtReceived(viewer,m_notificationSeenAtMs);
        }
        if (m_notificationSeenAtMs>m_notificationRemoteAtMs
            && (!upload || uploadedAt!=m_notificationSeenAtMs))
            QMetaObject::invokeMethod(this,[this]{pumpNotificationSeenAt(true);},
                                      Qt::QueuedConnection);
    });
}

QString OpenProofConnectionsController::draftStorageKey() const
{
    return m_viewerFid
        ? QStringLiteral("genycaster/draft-service/fid_%1").arg(m_viewerFid)
        : QString{};
}

void OpenProofConnectionsController::recordDraftMutation(
    const qulonglong fid, const bool deleted)
{
    if (!m_settings || !fid || fid!=m_viewerFid) return;
    const auto key=draftStorageKey();
    m_draftMutationSerial++;
    m_settings->setValue(key+QStringLiteral("/serial"),m_draftMutationSerial);
    m_settings->setValue(key+QStringLiteral("/dirty"),true);
    m_settings->setValue(key+QStringLiteral("/deleted"),deleted);
    m_settings->sync();
#if defined(Q_OS_WASM)
    EM_ASM({ Module.genycasterSyncBrowserData?.().catch(function() {}); });
#endif
    if (m_draftRemoteInitialized && !m_draftConflict) uploadDraftChange();
    else pumpDraftChanges();
}

void OpenProofConnectionsController::confirmDraftSnapshot(
    const qulonglong fid, const int revision)
{
    if (!m_settings || !fid || fid!=m_viewerFid || revision<=0
        || m_settings->value(draftStorageKey()+QStringLiteral("/dirty")).toBool())
        return;
    m_draftRevision=revision;
    m_settings->setValue(draftStorageKey()+QStringLiteral("/revision"),revision);
    m_settings->setValue(draftStorageKey()+QStringLiteral("/seen"),true);
    m_settings->sync();
#if defined(Q_OS_WASM)
    EM_ASM({ Module.genycasterSyncBrowserData?.().catch(function() {}); });
#endif
}

void OpenProofConnectionsController::refreshAccountDraft()
{
    // Explicit screen entry is not a mutation and never authorizes by FID
    // alone. This read is independent from the normal 25-second poll.
    pumpDraftChanges();
}

void OpenProofConnectionsController::pumpDraftChanges()
{
    if (!m_settings || !m_viewerFid ||
        !cloudAuthorizationReady() || !m_cloudServiceAvailable ||
        m_draftRequest || !trustedHttpsEndpoint(m_cloudUrl)) return;
    QUrl url=m_cloudUrl;
    url.setPath(QStringLiteral("/api/v1/cloud/drafts"));
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("id"),
                       QStringLiteral("00000000-0000-4000-8000-000000000002"));
    url.setQuery(query);
    auto request=QNetworkRequest{url};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(9'000);
    request.setRawHeader("Accept","application/json");
    authorizeCloudRequest(request);
    auto* reply=m_network.get(request);
    m_draftRequest=reply;
    const auto generation=m_grantGeneration;
    const auto viewer=m_viewerFid;
    connect(reply,&QNetworkReply::finished,this,[this,reply,generation,viewer] {
        if (m_draftRequest==reply) m_draftRequest=nullptr;
        const auto status=reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto bytes=reply->bytesAvailable()<=384*1024
            ? readOpenReply(reply):QByteArray{};
        reply->deleteLater();
        if (generation!=m_grantGeneration || viewer!=m_viewerFid
            || status!=200) return;
        const auto response=QJsonDocument::fromJson(bytes);
        if (!response.isObject() ||
            !response.object().value(QStringLiteral("items")).isArray()) return;
        const auto key=draftStorageKey();
        constexpr auto draftId="00000000-0000-4000-8000-000000000002";
        QJsonObject remote;
        for (const auto& value:response.object().value(QStringLiteral("items")).toArray()) {
            if (!value.isObject()) continue;
            const auto row=value.toObject();
            if (row.value(QStringLiteral("id")).toString()==QString::fromLatin1(draftId)) {
                remote=row;
                break;
            }
        }
        if (!remote.isEmpty()
            && remote.value(QStringLiteral("kind")).toString()!=QStringLiteral("cast")) {
            m_draftConflict=true;
            return; // A foreign record cannot be silently replaced by this adapter.
        }
        const int remoteRevision=remote.isEmpty()?0:
            remote.value(QStringLiteral("revision")).toInt(-1);
        if (remoteRevision<0) return;
        const bool deleted=!remote.isEmpty()
            && !remote.value(QStringLiteral("deleted_at")).isNull();
        const auto localDocumentKey=QStringLiteral(
            "composer/accounts/fid_%1/richDraftV1").arg(viewer);
        const bool hasLocalDraft=m_settings->contains(localDocumentKey);
        bool dirty=m_settings->value(key+QStringLiteral("/dirty")).toBool();
        // The database is canonical for an existing account draft. A
        // pre-account local document or an older pending edit must never
        // prevent another device's newer revision from being displayed.
        // Preserve any differing local work *before* accepting the server
        // version. An active editor still refuses remote application.
        const bool seen=m_settings->value(key+QStringLiteral("/seen")).toBool();
        const auto previous=m_settings->value(localDocumentKey).toByteArray();
        const auto localDocument=QJsonDocument::fromJson(previous);
        const auto serverDocument=remote.value(QStringLiteral("content")).toObject()
            .value(QStringLiteral("document")).toObject();
        const bool differs=hasLocalDraft &&
            (deleted || !localDocument.isObject()
                || localDocument.object()!=serverDocument);
        const bool staleDirty=dirty && remoteRevision>m_draftRevision;
        if (remoteRevision==0 && !seen && hasLocalDraft && !dirty) {
            dirty=true;
            m_settings->setValue(key+QStringLiteral("/dirty"),true);
            m_settings->setValue(key+QStringLiteral("/deleted"),false);
            m_settings->sync();
        } else if (remoteRevision>0 &&
                   (!seen || staleDirty || (differs && remoteRevision==m_draftRevision))) {
            if (differs && !previous.isEmpty()) {
                const auto backupKey=key+QStringLiteral("/legacy-device-backup");
                if (!m_settings->contains(backupKey))
                    m_settings->setValue(backupKey,previous);
                if (staleDirty) {
                    const auto conflictKey=key+QStringLiteral("/conflict-device-backup/")
                        +QString::number(m_draftMutationSerial);
                    if (!m_settings->contains(conflictKey))
                        m_settings->setValue(conflictKey,previous);
                }
            }
            if (staleDirty) {
                // This older local version is safe in its own backup; it is
                // not entitled to overwrite a newer database document.
                dirty=false;
                m_draftConflict=false;
                m_settings->setValue(key+QStringLiteral("/dirty"),false);
            }
            m_settings->setValue(key+QStringLiteral("/seen"),true);
            m_settings->sync();
        }
        m_draftRemoteRevision=remoteRevision;
        m_draftRemoteInitialized=true;
        if (dirty && remoteRevision>m_draftRevision) {
            // A network acknowledgement may be lost after PostgreSQL has
            // committed the write. Recognize an identical server snapshot
            // rather than incorrectly locking the outbox in conflict state.
            const bool pendingDelete=m_settings->value(
                key+QStringLiteral("/deleted")).toBool();
            const auto serverDoc=remote.value(QStringLiteral("content")).toObject()
                .value(QStringLiteral("document")).toObject();
            const auto localDoc=QJsonDocument::fromJson(
                m_settings->value(localDocumentKey).toByteArray());
            if (pendingDelete==deleted
                && (deleted || (localDoc.isObject() && !serverDoc.isEmpty()
                    && localDoc.object()==serverDoc))) {
                m_draftRevision=remoteRevision;
                m_draftConflict=false;
                m_settings->setValue(key+QStringLiteral("/revision"),remoteRevision);
                m_settings->setValue(key+QStringLiteral("/seen"),true);
                m_settings->setValue(key+QStringLiteral("/dirty"),false);
                m_settings->sync();
#if defined(Q_OS_WASM)
                EM_ASM({ Module.genycasterSyncBrowserData?.().catch(function() {}); });
#endif
                return;
            }
        }
        if (dirty) {
            if (m_draftRevision!=remoteRevision) {
                // Both versions remain intact: the unsent local draft stays
                // durable, and the other device's draft stays on the server.
                m_draftConflict=true;
                return;
            }
            m_draftConflict=false;
            QMetaObject::invokeMethod(this,[this]{uploadDraftChange();},
                                      Qt::QueuedConnection);
            return;
        }
        m_draftConflict=false;
        if (remoteRevision==0 || (remoteRevision==m_draftRevision
            && (deleted ? !hasLocalDraft : !differs))) {
            m_settings->setValue(key+QStringLiteral("/seen"),true);
            return;
        }
        if (!deleted && !remote.value(QStringLiteral("content")).isObject())
            return;
        const auto content=remote.value(QStringLiteral("content")).toObject();
        if (!deleted && !content.value(QStringLiteral("document")).isObject())
            return;
        const QByteArray serialized=deleted ? QByteArray{}
            : QJsonDocument{content.value(QStringLiteral("document")).toObject()}
                  .toJson(QJsonDocument::Compact);
        // The UI adapter rejects delivery while the user is editing. Only
        // its explicit acknowledgement advances the persistent revision.
        emit cloudDraftSnapshotReceived(viewer,serialized,deleted,remoteRevision);
    });
}

void OpenProofConnectionsController::uploadDraftChange()
{
    if (!m_settings || !m_draftRemoteInitialized || m_draftConflict ||
        !m_viewerFid || !cloudAuthorizationReady() ||
        !m_cloudServiceAvailable || m_draftRequest ||
        m_draftRemoteRevision!=m_draftRevision ||
        !m_settings->value(draftStorageKey()+QStringLiteral("/dirty")).toBool())
        return;
    const auto key=draftStorageKey();
    const bool deleted=m_settings->value(key+QStringLiteral("/deleted")).toBool();
    QJsonObject content;
    if (!deleted) {
        const auto localKey=QStringLiteral(
            "composer/accounts/fid_%1/richDraftV1").arg(m_viewerFid);
        const auto doc=QJsonDocument::fromJson(m_settings->value(localKey).toByteArray());
        if (!doc.isObject()) return;
        content.insert(QStringLiteral("document"),doc.object());
    }
    const QJsonObject body{
        {QStringLiteral("id"),QStringLiteral("00000000-0000-4000-8000-000000000002")},
        {QStringLiteral("kind"),QStringLiteral("cast")},
        {QStringLiteral("title"),QString{}},
        {QStringLiteral("content"),content},
        {QStringLiteral("is_deleted"),deleted},
        {QStringLiteral("revision"),m_draftRevision}
    };
    const auto data=QJsonDocument{body}.toJson(QJsonDocument::Compact);
    if (data.size()>188*1024) return; // Do not abandon the local pending draft.
    QUrl url=m_cloudUrl;
    url.setPath(QStringLiteral("/api/v1/cloud/drafts"));
    auto request=QNetworkRequest{url};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(9'000);
    request.setRawHeader("Accept","application/json");
    authorizeCloudRequest(request);
    request.setHeader(QNetworkRequest::ContentTypeHeader,QStringLiteral("application/json"));
    auto* reply=m_network.put(request,data);
    m_draftRequest=reply;
    const auto generation=m_grantGeneration;
    const auto viewer=m_viewerFid;
    const auto serial=m_draftMutationSerial;
    connect(reply,&QNetworkReply::finished,this,[this,reply,generation,viewer,serial] {
        if (m_draftRequest==reply) m_draftRequest=nullptr;
        const auto status=reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto bytes=reply->bytesAvailable()<=256*1024
            ? readOpenReply(reply):QByteArray{};
        reply->deleteLater();
        if (generation!=m_grantGeneration || viewer!=m_viewerFid) return;
        if (status==409) {
            m_draftRemoteInitialized=false;
            QMetaObject::invokeMethod(this,[this]{pumpDraftChanges();},
                                      Qt::QueuedConnection);
            return;
        }
        if (status!=200) return;
        const auto response=QJsonDocument::fromJson(bytes);
        const int next=response.isObject()
            ? response.object().value(QStringLiteral("item")).toObject()
                .value(QStringLiteral("revision")).toInt(-1):-1;
        if (next<=m_draftRevision) return;
        m_draftRevision=next;
        m_draftRemoteRevision=next;
        const auto stateKey=draftStorageKey();
        m_settings->setValue(stateKey+QStringLiteral("/revision"),next);
        m_settings->setValue(stateKey+QStringLiteral("/seen"),true);
        if (serial==m_draftMutationSerial)
            m_settings->setValue(stateKey+QStringLiteral("/dirty"),false);
        m_settings->sync();
#if defined(Q_OS_WASM)
        EM_ASM({ Module.genycasterSyncBrowserData?.().catch(function() {}); });
#endif
        if (serial!=m_draftMutationSerial)
            QMetaObject::invokeMethod(this,[this]{uploadDraftChange();},
                                      Qt::QueuedConnection);
    });
}

void OpenProofConnectionsController::reconcileLinkedIn()
{
    if (m_linkedInReconciled || !m_settings || !m_verified
        || !m_cloudServiceAvailable || !cloudAuthorizationReady()
        || m_cloudRequest || !isConnected(QStringLiteral("linkedin"))) return;
    const QString key=manualLinkedInSettingKey();
    if (key.isEmpty()) return;
    m_linkedInReconciled=true;
    if (m_settings->value(key+QStringLiteral(".cloudDirty")).toBool())
        uploadManualLinkedInCloud();
    else
        restoreManualLinkedInCloud();
}

void OpenProofConnectionsController::uploadManualLinkedInCloud()
{
    sendCloudLinkedInRequest(true);
}

void OpenProofConnectionsController::restoreManualLinkedInCloud()
{
    sendCloudLinkedInRequest(false);
}

void OpenProofConnectionsController::sendCloudLinkedInRequest(const bool upload)
{
    if (!m_cloudServiceAvailable || !m_verified || !m_viewerFid || !m_settings
        || !isConnected(QStringLiteral("linkedin")) || m_cloudRequest
        || m_accountBearer.isEmpty()) {
        m_cloudError = QStringLiteral("Verified OpenProof authorization and active cloud storage are required.");
        emit cloudStateChanged();
        return;
    }
    QUrl url = m_cloudUrl;
    url.setPath(QStringLiteral("/api/v1/cloud/connections"));
    auto request = QNetworkRequest{url};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(9'000);
    request.setRawHeader("Accept", "application/json");
    request.setRawHeader("Authorization", "Bearer " + m_accountBearer);
    const QString uploadedUrl=upload ? manualLinkedInUrl() : QString{};
    QNetworkReply* reply{};
    if (upload) {
        QJsonObject body{
            {QStringLiteral("provider"), QStringLiteral("linkedin")},
            {QStringLiteral("publicly_visible"), false}
        };
        body.insert(QStringLiteral("manual_profile_url"),
                    uploadedUrl.isEmpty() ? QJsonValue{QJsonValue::Null} : QJsonValue{uploadedUrl});
        request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
        reply = m_network.put(request, QJsonDocument{body}.toJson(QJsonDocument::Compact));
    } else {
        reply = m_network.get(request);
    }
    m_cloudRequest = reply;
    m_cloudError.clear();
    const auto generation = m_grantGeneration;
    emit cloudStateChanged();
    connect(reply, &QNetworkReply::finished, this,
            [this, reply, generation, upload, uploadedUrl] {
        if (generation != m_grantGeneration) {
            reply->deleteLater();
            return;
        }
        if (m_cloudRequest == reply) m_cloudRequest = nullptr;
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto bytes = reply->bytesAvailable() < 64 * 1024
            ? readOpenReply(reply) : QByteArray{};
        reply->deleteLater();
        // LinkedIn refresh must release the shared request lane for bookmarks
        // and read-watermark changes, including when the refresh fails.
        QMetaObject::invokeMethod(this, [this] { pumpBookmarkChanges(); },
                                  Qt::QueuedConnection);
        const auto response = QJsonDocument::fromJson(bytes);
        if (status != 200 || !response.isObject()) {
            m_linkedInReconciled = false;
            m_cloudError = status == 401
                ? QStringLiteral("Reauthorize OpenProof to sync LinkedIn.")
                : QStringLiteral("LinkedIn cloud sync is unavailable. The local URL is unchanged.");
            emit cloudStateChanged();
            return;
        }
        if (upload) {
            if (!response.object().value(QStringLiteral("item")).isObject()) {
                m_linkedInReconciled = false;
                m_cloudError = QStringLiteral("LinkedIn cloud update was not confirmed.");
            } else {
                const QString key = manualLinkedInSettingKey();
                const bool superseded = uploadedUrl != manualLinkedInUrl();
                if (!key.isEmpty() && !superseded)
                    m_settings->setValue(key + QStringLiteral(".cloudDirty"), false);
                m_settings->sync();
                m_cloudError.clear();
                if (superseded)
                    QMetaObject::invokeMethod(this,[this]{uploadManualLinkedInCloud();},
                                              Qt::QueuedConnection);
            }
        } else {
            const QString key=manualLinkedInSettingKey();
            if (!key.isEmpty()
                && m_settings->value(key+QStringLiteral(".cloudDirty")).toBool()) {
                QMetaObject::invokeMethod(this,[this]{uploadManualLinkedInCloud();},
                                          Qt::QueuedConnection);
                emit cloudStateChanged();
                return;
            }
            const auto items = response.object().value(QStringLiteral("items")).toArray();
            bool foundLinkedIn = false;
            for (const auto& value : items) {
                if (!value.isObject()) continue;
                const auto object = value.toObject();
                if (object.value(QStringLiteral("provider")).toString()
                    != QStringLiteral("linkedin")) continue;
                foundLinkedIn = true;
                const QString manual = object.value(QStringLiteral("manual_profile_url")).toString();
                if (object.contains(QStringLiteral("manual_profile_url"))
                    && object.value(QStringLiteral("manual_profile_url")).isNull()) {
                    // Explicit restore applies the cloud deletion as well.
                    m_applyingCloudLinkedIn = true;
                    setManualLinkedInUrl({});
                    m_applyingCloudLinkedIn = false;
                } else if (!manual.isEmpty()) {
                    const QString existing = manualLinkedInUrl();
                    if (existing != manual) {
                        m_applyingCloudLinkedIn = true;
                        setManualLinkedInUrl(manual);
                        m_applyingCloudLinkedIn = false;
                    }
                }
                break;
            }
            // Existing self-authored URLs on older devices are migrated on
            // first verified login, never discarded just because cloud is empty.
            if (!foundLinkedIn && !manualLinkedInUrl().isEmpty())
                QMetaObject::invokeMethod(this, [this] { uploadManualLinkedInCloud(); },
                                          Qt::QueuedConnection);
        }
        emit cloudStateChanged();
    });
}


void OpenProofConnectionsController::fetchPublicActivitySource(qulonglong fid)
{
    if(!fid || !trustedHttpsEndpoint(m_cloudUrl))return;
    cancelNetworkReply(m_publicActivityRead,this);
    m_publicActivityFid=fid;
    m_publicActivitySource=QStringLiteral("casts");
    m_publicActivityGithubLogin.clear();
    emit streakChanged();
    QUrl url=m_cloudUrl;
    url.setPath(QStringLiteral("/api/v1/cloud/profile_activity"));
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("fid"),QString::number(fid));
    url.setQuery(query);
    auto request=QNetworkRequest{url};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(9000);
    request.setRawHeader("Accept","application/json");
    auto* reply=m_network.get(request);
    m_publicActivityRead=reply;
    connect(reply,&QNetworkReply::finished,this,[this,reply,fid] {
        if(m_publicActivityRead!=reply){reply->deleteLater();return;}
        m_publicActivityRead.clear();
        const auto status=reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto bytes=reply->bytesAvailable()<=1024?readOpenReply(reply):QByteArray{};
        reply->deleteLater();
        if(m_publicActivityFid!=fid)return;
        const auto doc=QJsonDocument::fromJson(bytes);
        const auto object=doc.object();
        if(status==200 && object.value(QStringLiteral("fid")).toString()
            ==QString::number(fid)) {
            const auto source=object.value(QStringLiteral("activity_source")).toString();
            const auto githubLogin=object.value(QStringLiteral("github_login")).toString();
            static const QRegularExpression publicLogin{
                QStringLiteral("^[A-Za-z0-9](?:[A-Za-z0-9-]{0,37}[A-Za-z0-9])?$")};
            m_publicActivityGithubLogin=publicLogin.match(githubLogin).hasMatch()
                ?githubLogin:QString{};
            m_publicActivitySource=source==QStringLiteral("github")
                && !m_publicActivityGithubLogin.isEmpty()
                ?source:QStringLiteral("casts");
        }
        emit streakChanged();
    });
}

// Private sticker library is canonical in the Genycaster account database.
// Never treat QSettings, a remembered FID, or a local Pro label as an install.
QString OpenProofConnectionsController::stickerPreviewBaseUrl() const
{
    return QString::fromUtf8(genycaster::deployment::browserGateway.data())
        + QStringLiteral("/v1/browser/sticker-previews?id=");
}

void OpenProofConnectionsController::fetchStickerPacks()
{
    if (!m_viewerFid || !cloudAuthorizationReady()
        || !trustedHttpsEndpoint(m_cloudUrl) || m_stickerPacksWrite
        || m_stickerPacksRead) return;
    const auto now=QDateTime::currentMSecsSinceEpoch();
    if (m_stickerPacksFetchedAt > 0 && now-m_stickerPacksFetchedAt
        < (m_stickerPacksLoaded ? 30'000 : 8'000)) return;
    m_stickerPacksFetchedAt=now;
    QUrl url=m_cloudUrl;
    url.setPath(QStringLiteral("/api/v1/cloud/sticker_packs"));
    auto request=QNetworkRequest{url};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(9'000);
    request.setRawHeader("Accept","application/json");
    authorizeCloudRequest(request);
    auto* const reply=m_network.get(request);
    m_stickerPacksRead=reply;
    emit stickerPacksChanged();
    const auto viewer=m_viewerFid;
    const auto generation=m_grantGeneration;
    connect(reply,&QNetworkReply::finished,this,[this,reply,viewer,generation] {
        if (m_stickerPacksRead!=reply) {reply->deleteLater();return;}
        m_stickerPacksRead.clear();
        const auto status=reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto bytes=reply->bytesAvailable()<=4096?readOpenReply(reply):QByteArray{};
        reply->deleteLater();
        if (viewer!=m_viewerFid || generation!=m_grantGeneration)return;
        const auto doc=QJsonDocument::fromJson(bytes);
        const auto library=doc.object().value(QStringLiteral("library")).toObject();
        const auto ids=library.value(QStringLiteral("pack_ids")).toArray();
        const auto revision=library.value(QStringLiteral("revision")).toInteger(-1);
        QStringList next{};
        bool valid=status==200 && doc.isObject()
            && library.value(QStringLiteral("pack_ids")).isArray()
            && revision>=0 && ids.size()<=12;
        for(const auto& value:ids) {
            const auto id=value.toString();
            if(!value.isString() || (id!=QStringLiteral("njal")
                  && id!=QStringLiteral("cream-cat-pro")) || next.contains(id)) {
                valid=false;break;
            }
            next.push_back(id);
        }
        if(valid) {
            m_stickerPackIds=std::move(next);
            m_stickerPacksRevision=revision;
            m_stickerPacksLoaded=true;
            m_stickerPacksError.clear();
        } else {
            m_stickerPacksLoaded=false;
            m_stickerPacksError=status==503
                ?QStringLiteral("sticker_library_unavailable")
                :QStringLiteral("sticker_library_load_failed");
        }
        emit stickerPacksChanged();
    });
}

void OpenProofConnectionsController::setStickerPackInstalled(
    const QString& id,const bool installed)
{
    if ((id!=QStringLiteral("njal") && id!=QStringLiteral("cream-cat-pro"))
        || !m_viewerFid || !cloudAuthorizationReady()
        || !trustedHttpsEndpoint(m_cloudUrl) || !m_stickerPacksLoaded
        || m_stickerPacksRead || m_stickerPacksWrite) return;
    const bool already=m_stickerPackIds.contains(id);
    if(already==installed)return;
    // Also enforced by the server, using the current verified subscription.
    if(installed && id==QStringLiteral("cream-cat-pro")) {
        const auto pro=proEntitlements();
        if(pro.value(QStringLiteral("status")).toString()!=QStringLiteral("verified")
           || pro.value(QStringLiteral("eligible")).toBool()!=true) {
            m_stickerPacksError=QStringLiteral("geny_pro_required");
            emit stickerPacksChanged();
            fetchProEntitlements(true);
            return;
        }
    }
    QStringList next=m_stickerPackIds;
    if(installed)next.push_back(id);
    else next.removeAll(id);
    QUrl url=m_cloudUrl;
    url.setPath(QStringLiteral("/api/v1/cloud/sticker_packs"));
    auto request=QNetworkRequest{url};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(10'000);
    request.setRawHeader("Accept","application/json");
    request.setHeader(QNetworkRequest::ContentTypeHeader,QStringLiteral("application/json"));
    authorizeCloudRequest(request);
    const auto payload=QJsonDocument{QJsonObject{
        {QStringLiteral("pack_ids"),QJsonArray::fromStringList(next)},
        {QStringLiteral("revision"),m_stickerPacksRevision}
    }}.toJson(QJsonDocument::Compact);
    auto* const reply=m_network.put(request,payload);
    m_stickerPacksWrite=reply;
    m_stickerPacksError.clear();
    emit stickerPacksChanged();
    const auto viewer=m_viewerFid;
    const auto generation=m_grantGeneration;
    connect(reply,&QNetworkReply::finished,this,[this,reply,viewer,generation] {
        if(m_stickerPacksWrite!=reply){reply->deleteLater();return;}
        m_stickerPacksWrite.clear();
        const auto status=reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto bytes=reply->bytesAvailable()<=4096?readOpenReply(reply):QByteArray{};
        reply->deleteLater();
        if(viewer!=m_viewerFid || generation!=m_grantGeneration)return;
        const auto doc=QJsonDocument::fromJson(bytes);
        const auto library=doc.object().value(QStringLiteral("library")).toObject();
        const auto ids=library.value(QStringLiteral("pack_ids")).toArray();
        const auto revision=library.value(QStringLiteral("revision")).toInteger(-1);
        bool valid=status==200 && library.value(QStringLiteral("pack_ids")).isArray()
            && revision>=0 && ids.size()<=12;
        QStringList confirmed{};
        for(const auto& value:ids) {
            const auto id=value.toString();
            if(!value.isString() || (id!=QStringLiteral("njal")
                && id!=QStringLiteral("cream-cat-pro")) || confirmed.contains(id)) {
                valid=false;break;
            }
            confirmed.push_back(id);
        }
        if(valid) {
            m_stickerPackIds=std::move(confirmed);
            m_stickerPacksRevision=revision;
            m_stickerPacksLoaded=true;
            m_stickerPacksFetchedAt=QDateTime::currentMSecsSinceEpoch();
            m_stickerPacksError.clear();
        } else {
            m_stickerPacksError=status==403?QStringLiteral("geny_pro_required")
                :status==409?QStringLiteral("sticker_library_conflict")
                :QStringLiteral("sticker_library_save_failed");
            m_stickerPacksLoaded=false;
            m_stickerPacksFetchedAt=0;
            fetchStickerPacks(); // Reconcile server revision; never claim success locally.
        }
        emit stickerPacksChanged();
    });
}

// Account-owned mute policy: no Farcaster protocol messages or wallet
// signatures are issued here. It is private to the verified OpenProof FID.
void OpenProofConnectionsController::fetchMutedProfiles()
{
    if (!m_viewerFid || !cloudAuthorizationReady()
        || !trustedHttpsEndpoint(m_cloudUrl) || m_mutedProfilesWrite
        || m_mutedProfilesRead) return;
    const auto now=QDateTime::currentMSecsSinceEpoch();
    if(m_mutedProfilesFetchedAt > 0
       && now-m_mutedProfilesFetchedAt < (m_mutedProfilesLoaded ? 60'000 : 10'000))
        return;
    m_mutedProfilesFetchedAt=now;
    QUrl url=m_cloudUrl;
    url.setPath(QStringLiteral("/api/v1/cloud/muted_profiles"));
    auto request=QNetworkRequest{url};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(9000);
    request.setRawHeader("Accept","application/json");
    authorizeCloudRequest(request);
    auto* const reply=m_network.get(request);
    m_mutedProfilesRead=reply;
    const auto viewer=m_viewerFid;
    const auto generation=m_grantGeneration;
    connect(reply,&QNetworkReply::finished,this,[this,reply,viewer,generation]{
        if(m_mutedProfilesRead!=reply){reply->deleteLater();return;}
        m_mutedProfilesRead.clear();
        const auto status=reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto bytes=reply->bytesAvailable()<=8192?readOpenReply(reply):QByteArray{};
        reply->deleteLater();
        if(viewer!=m_viewerFid || generation!=m_grantGeneration)return;
        const auto doc=QJsonDocument::fromJson(bytes);
        const auto preferences=doc.object().value(QStringLiteral("preferences")).toObject();
        const auto ids=preferences.value(QStringLiteral("muted_fids")).toArray();
        const auto revision=preferences.value(QStringLiteral("revision")).toInteger(-1);
        if(status!=200 || !doc.isObject() || !preferences.contains(QStringLiteral("muted_fids"))
            || !preferences.value(QStringLiteral("muted_fids")).isArray()
            || revision<0 || ids.size()>256){
            m_mutedProfilesError=QStringLiteral("Could not load muted accounts");
            emit mutedProfilesChanged();
            return;
        }
        QStringList next{};
        bool valid=true;
        for(const auto& fid:ids){
            const auto value=fid.toString();
            if(value.isEmpty() || value==QString::number(viewer)
               || !QRegularExpression{QStringLiteral("^[1-9][0-9]{0,18}$")}
                       .match(value).hasMatch() || next.contains(value)){
                valid=false;break;
            }
            next.push_back(value);
        }
        if(!valid){
            m_mutedProfilesError=QStringLiteral("Invalid mute preferences");
            emit mutedProfilesChanged();
            return;
        }
        m_mutedProfileFids=std::move(next);
        m_mutedProfilesRevision=revision;
        m_mutedProfilesLoaded=true;
        m_mutedProfilesError.clear();
        emit mutedProfilesChanged();
    });
}

void OpenProofConnectionsController::setProfileMuted(
    const qulonglong targetFid,const bool muted)
{
    if(!m_viewerFid || !m_mutedProfilesLoaded || !cloudAuthorizationReady()
       || !trustedHttpsEndpoint(m_cloudUrl) || m_mutedProfilesWrite
       || targetFid==0 || targetFid==m_viewerFid
       || targetFid>9'007'199'254'740'991ULL)return;
    const QString target=QString::number(targetFid);
    QStringList next=m_mutedProfileFids;
    const bool present=next.contains(target);
    if(present==muted)return;
    if(muted){
        if(next.size()>=256)return;
        next.push_back(target);
    }else next.removeAll(target);
    std::sort(next.begin(),next.end());
    QUrl url=m_cloudUrl;
    url.setPath(QStringLiteral("/api/v1/cloud/muted_profiles"));
    auto request=QNetworkRequest{url};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(10'000);
    request.setRawHeader("Accept","application/json");
    request.setHeader(QNetworkRequest::ContentTypeHeader,QStringLiteral("application/json"));
    authorizeCloudRequest(request);
    const auto payload=QJsonDocument{QJsonObject{
        {QStringLiteral("muted_fids"),QJsonArray::fromStringList(next)},
        {QStringLiteral("revision"),m_mutedProfilesRevision}
    }}.toJson(QJsonDocument::Compact);
    auto* const reply=m_network.put(request,payload);
    m_mutedProfilesWrite=reply;
    m_mutedProfilesError.clear();
    emit mutedProfilesChanged();
    const auto viewer=m_viewerFid;
    const auto generation=m_grantGeneration;
    connect(reply,&QNetworkReply::finished,this,[this,reply,viewer,generation]{
        if(m_mutedProfilesWrite!=reply){reply->deleteLater();return;}
        m_mutedProfilesWrite.clear();
        const auto status=reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto bytes=reply->bytesAvailable()<=8192?readOpenReply(reply):QByteArray{};
        reply->deleteLater();
        if(viewer!=m_viewerFid || generation!=m_grantGeneration)return;
        const auto doc=QJsonDocument::fromJson(bytes);
        const auto preferences=doc.object().value(QStringLiteral("preferences")).toObject();
        const auto ids=preferences.value(QStringLiteral("muted_fids")).toArray();
        const auto revision=preferences.value(QStringLiteral("revision")).toInteger(-1);
        if(status==200 && preferences.value(QStringLiteral("muted_fids")).isArray()
           && revision>=0 && ids.size()<=256){
            QStringList confirmed;
            for(const auto& id:ids){
                const auto value=id.toString();
                if(value.isEmpty()) { confirmed.clear();break; }
                confirmed.push_back(value);
            }
            m_mutedProfileFids=std::move(confirmed);
            m_mutedProfilesRevision=revision;
            m_mutedProfilesLoaded=true;
            m_mutedProfilesFetchedAt=QDateTime::currentMSecsSinceEpoch();
            m_mutedProfilesError.clear();
        }else{
            m_mutedProfilesError=status==409
                ?QStringLiteral("Mute preferences changed on another device")
                :QStringLiteral("Could not update muted accounts");
            m_mutedProfilesFetchedAt=0;
            m_mutedProfilesLoaded=false;
            fetchMutedProfiles(); // Refresh the canonical revision; never overwrite blindly.
        }
        emit mutedProfilesChanged();
    });
}

// GenyBuzz is an app-owned attention event. These requests reuse only the
// verified cloud account grant; neither a protocol writer nor wallet is touched.
void OpenProofConnectionsController::fetchGenyBuzzPreferences()
{
    if (!m_viewerFid || !cloudAuthorizationReady() || !trustedHttpsEndpoint(m_cloudUrl)
        || m_buzzPreferenceRead || m_buzzPreferenceWrite) return;
    const auto now=QDateTime::currentMSecsSinceEpoch();
    if (m_buzzPreferencesReady && now-m_buzzPreferencesFetchedAt<60'000) return;
    QUrl url=m_cloudUrl;
    url.setPath(QStringLiteral("/api/v1/cloud/buzz/preferences"));
    QNetworkRequest request{url};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(9'000);
    request.setRawHeader("Accept","application/json");
    authorizeCloudRequest(request);
    auto* const reply=m_network.get(request);
    m_buzzPreferenceRead=reply;
    const auto viewer=m_viewerFid;
    const auto generation=m_grantGeneration;
    connect(reply,&QNetworkReply::finished,this,[this,reply,viewer,generation] {
        if (m_buzzPreferenceRead!=reply){reply->deleteLater();return;}
        m_buzzPreferenceRead.clear();
        const auto status=reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto bytes=reply->isReadable() && reply->bytesAvailable()<=4096
            ?readOpenReply(reply):QByteArray{};
        reply->deleteLater();
        if (viewer!=m_viewerFid || generation!=m_grantGeneration)return;
        const auto value=QJsonDocument::fromJson(bytes).object()
            .value(QStringLiteral("preferences")).toObject();
        const auto revision=value.value(QStringLiteral("revision")).toInteger(-1);
        if (status==200 && value.value(QStringLiteral("enabled")).isBool()
            && revision>=0) {
            m_buzzPreferences=value.toVariantMap();
            m_buzzPreferencesReady=true;
            m_buzzPreferencesFetchedAt=QDateTime::currentMSecsSinceEpoch();
            m_buzzError.clear();
        } else {
            m_buzzError=QStringLiteral("buzz_unavailable");
        }
        emit genyBuzzChanged();
    });
}

void OpenProofConnectionsController::setGenyBuzzEnabled(const bool enabled)
{
    if (!m_buzzPreferencesReady || !m_viewerFid || !cloudAuthorizationReady()
        || !trustedHttpsEndpoint(m_cloudUrl) || m_buzzPreferenceWrite)return;
    const auto revision=m_buzzPreferences.value(QStringLiteral("revision")).toLongLong();
    QUrl url=m_cloudUrl;
    url.setPath(QStringLiteral("/api/v1/cloud/buzz/preferences"));
    QNetworkRequest request{url};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(10'000);
    request.setHeader(QNetworkRequest::ContentTypeHeader,QStringLiteral("application/json"));
    request.setRawHeader("Accept","application/json");
    authorizeCloudRequest(request);
    const QJsonObject payload{{QStringLiteral("enabled"),enabled},
                              {QStringLiteral("revision"),revision}};
    auto* const reply=m_network.put(request,
        QJsonDocument{payload}.toJson(QJsonDocument::Compact));
    m_buzzPreferenceWrite=reply;
    m_buzzError.clear();
    emit genyBuzzChanged();
    const auto viewer=m_viewerFid;
    const auto generation=m_grantGeneration;
    connect(reply,&QNetworkReply::finished,this,[this,reply,viewer,generation] {
        if (m_buzzPreferenceWrite!=reply){reply->deleteLater();return;}
        m_buzzPreferenceWrite.clear();
        const auto status=reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto bytes=reply->isReadable() && reply->bytesAvailable()<=4096
            ?readOpenReply(reply):QByteArray{};
        reply->deleteLater();
        if (viewer!=m_viewerFid || generation!=m_grantGeneration)return;
        const auto value=QJsonDocument::fromJson(bytes).object()
            .value(QStringLiteral("preferences")).toObject();
        const auto returnedRevision=value.value(QStringLiteral("revision")).toInteger(-1);
        if (status==200 && value.value(QStringLiteral("enabled")).isBool()
            && returnedRevision>=0) {
            m_buzzPreferences=value.toVariantMap();
            m_buzzPreferencesReady=true;
            m_buzzPreferencesFetchedAt=QDateTime::currentMSecsSinceEpoch();
            m_buzzError.clear();
            if (!value.value(QStringLiteral("enabled")).toBool())m_buzzInbox.clear();
        } else {
            m_buzzPreferencesReady=false;
            m_buzzPreferencesFetchedAt=0;
            m_buzzError=status==409?QStringLiteral("buzz_preferences_conflict")
                                   :QStringLiteral("buzz_unavailable");
        }
        emit genyBuzzChanged();
        if (!m_buzzPreferencesReady)fetchGenyBuzzPreferences();
    });
}

void OpenProofConnectionsController::sendGenyBuzz(
    const qulonglong targetFid,const QString& targetKind,const QString& context)
{
    if (m_buzzSend)return;
    if (!m_viewerFid || !cloudAuthorizationReady() || !trustedHttpsEndpoint(m_cloudUrl)
        || targetFid==0 || targetFid>9'007'199'254'740'991ULL
        || targetFid==m_viewerFid
        || (targetKind!=QStringLiteral("farcaster")
            && targetKind!=QStringLiteral("hypersnap")
            && targetKind!=QStringLiteral("auto"))
        // No DM-context sending until the server can verify conversation
        // membership; a caller must not manufacture that relationship.
        || context!=QStringLiteral("profile")) {
        m_buzzError=QStringLiteral("buzz_unavailable");
        emit genyBuzzChanged();
        return;
    }
    QUrl url=m_cloudUrl;
    url.setPath(QStringLiteral("/api/v1/cloud/buzz"));
    QNetworkRequest request{url};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(12'000);
    request.setHeader(QNetworkRequest::ContentTypeHeader,QStringLiteral("application/json"));
    request.setRawHeader("Accept","application/json");
    authorizeCloudRequest(request);
    const QJsonObject payload{
        {QStringLiteral("target_fid"),QString::number(targetFid)},
        {QStringLiteral("target_kind"),targetKind},
        {QStringLiteral("context"),context}
    };
    auto* const reply=m_network.post(request,
        QJsonDocument{payload}.toJson(QJsonDocument::Compact));
    m_buzzSend=reply;
    m_buzzError.clear();
    m_buzzLastSentFid=0;
    emit genyBuzzChanged();
    const auto viewer=m_viewerFid;
    const auto generation=m_grantGeneration;
    connect(reply,&QNetworkReply::finished,this,[this,reply,viewer,generation,targetFid] {
        if (m_buzzSend!=reply){reply->deleteLater();return;}
        m_buzzSend.clear();
        const auto status=reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto bytes=reply->isReadable() && reply->bytesAvailable()<=4096
            ?readOpenReply(reply):QByteArray{};
        reply->deleteLater();
        if (viewer!=m_viewerFid || generation!=m_grantGeneration)return;
        const auto responsePayload=QJsonDocument::fromJson(bytes).object();
        if (status==201 && responsePayload.value(QStringLiteral("item")).isObject()) {
            m_buzzLastSentFid=targetFid;
            m_buzzError.clear();
        } else {
            m_buzzLastSentFid=0;
            const auto code=responsePayload.value(QStringLiteral("error")).toString();
            m_buzzError=code==QStringLiteral("buzz_rate_limited")
                ||code==QStringLiteral("buzz_not_available")?code
                :QStringLiteral("buzz_unavailable");
        }
        emit genyBuzzChanged();
    });
}

void OpenProofConnectionsController::fetchGenyBuzzInbox()
{
    if (!m_viewerFid || !cloudAuthorizationReady() || !trustedHttpsEndpoint(m_cloudUrl)
        || m_buzzInboxRead || m_buzzAck) return;
    QUrl url=m_cloudUrl;
    url.setPath(QStringLiteral("/api/v1/cloud/buzz/inbox"));
    QNetworkRequest request{url};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(9'000);
    request.setRawHeader("Accept","application/json");
    authorizeCloudRequest(request);
    auto* const reply=m_network.get(request);
    m_buzzInboxRead=reply;
    const auto viewer=m_viewerFid;
    const auto generation=m_grantGeneration;
    connect(reply,&QNetworkReply::finished,this,[this,reply,viewer,generation] {
        if (m_buzzInboxRead!=reply){reply->deleteLater();return;}
        m_buzzInboxRead.clear();
        const auto status=reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto bytes=reply->isReadable() && reply->bytesAvailable()<=16384
            ?readOpenReply(reply):QByteArray{};
        reply->deleteLater();
        if (viewer!=m_viewerFid || generation!=m_grantGeneration)return;
        const auto doc=QJsonDocument::fromJson(bytes);
        const auto items=doc.object().value(QStringLiteral("items")).toArray();
        if (status!=200 || !doc.isObject()
            || !doc.object().value(QStringLiteral("items")).isArray()
            || items.size()>20)return;
        QVariantList confirmed;
        for(const auto& entry:items) {
            const auto item=entry.toObject();
            if (item.value(QStringLiteral("id")).toString().isEmpty()
                || item.value(QStringLiteral("sender_fid")).toString().isEmpty()
                || !item.value(QStringLiteral("context")).isString())return;
            confirmed.push_back(item.toVariantMap());
        }
        m_buzzInbox=std::move(confirmed);
        emit genyBuzzChanged();
    });
}

void OpenProofConnectionsController::acknowledgeGenyBuzz(const QString& id)
{
    if (!m_viewerFid || !cloudAuthorizationReady() || !trustedHttpsEndpoint(m_cloudUrl)
        || m_buzzAck
        || !QRegularExpression{QStringLiteral(
            "^[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[1-8][0-9a-fA-F]{3}-[89abAB][0-9a-fA-F]{3}-[0-9a-fA-F]{12}$")}
            .match(id).hasMatch())return;
    QUrl url=m_cloudUrl;
    url.setPath(QStringLiteral("/api/v1/cloud/buzz/ack"));
    QNetworkRequest request{url};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(9'000);
    request.setHeader(QNetworkRequest::ContentTypeHeader,QStringLiteral("application/json"));
    request.setRawHeader("Accept","application/json");
    authorizeCloudRequest(request);
    const QJsonObject payload{{QStringLiteral("id"),id}};
    auto* const reply=m_network.post(request,
        QJsonDocument{payload}.toJson(QJsonDocument::Compact));
    m_buzzAck=reply;
    const auto viewer=m_viewerFid;
    const auto generation=m_grantGeneration;
    connect(reply,&QNetworkReply::finished,this,[this,reply,viewer,generation,id] {
        if (m_buzzAck!=reply){reply->deleteLater();return;}
        m_buzzAck.clear();
        const auto status=reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        reply->deleteLater();
        if (viewer!=m_viewerFid || generation!=m_grantGeneration)return;
        if (status==200) {
            QVariantList retained;
            for(const auto& value:m_buzzInbox)
                if (value.toMap().value(QStringLiteral("id")).toString()!=id)
                    retained.push_back(value);
            m_buzzInbox=std::move(retained);
            emit genyBuzzChanged();
            // Drain a bounded inbox one item at a time; never busy-loop on a
            // failed acknowledgement or a missing account grant.
            fetchGenyBuzzInbox();
        }
    });
}

void OpenProofConnectionsController::fetchStreakPreferences()
{
    if(!m_viewerFid || !cloudAuthorizationReady() ||
       !trustedHttpsEndpoint(m_cloudUrl) || m_streakPreferencesWrite)return;
    cancelNetworkReply(m_streakPreferencesRead,this);
    QUrl url=m_cloudUrl;
    url.setPath(QStringLiteral("/api/v1/cloud/streak/preferences"));
    auto request=QNetworkRequest{url};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(9000);
    request.setRawHeader("Accept","application/json");
    authorizeCloudRequest(request);
    auto* reply=m_network.get(request);
    m_streakPreferencesRead=reply;
    const auto viewer=m_viewerFid;
    const auto generation=m_grantGeneration;
    connect(reply,&QNetworkReply::finished,this,[this,reply,viewer,generation] {
        if(m_streakPreferencesRead!=reply){reply->deleteLater();return;}
        m_streakPreferencesRead.clear();
        const auto status=reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto body=reply->bytesAvailable()<=2048?readOpenReply(reply):QByteArray{};
        reply->deleteLater();
        if(m_viewerFid!=viewer || m_grantGeneration!=generation)return;
        const auto doc=QJsonDocument::fromJson(body);
        if(status==200 && doc.isObject()
           && doc.object().value(QStringLiteral("preferences")).isObject()) {
            m_streakPreferences=doc.object().value(QStringLiteral("preferences"))
                .toObject().toVariantMap();
            emit streakChanged();
        }
    });
}

void OpenProofConnectionsController::setStreakPreferences(
    const QString& activitySource,bool leaderboardVisible)
{
    if(activitySource!=QStringLiteral("casts") &&
       activitySource!=QStringLiteral("github"))return;
    if(!m_viewerFid || !cloudAuthorizationReady() ||
       !trustedHttpsEndpoint(m_cloudUrl) || m_streakPreferencesWrite)return;
    const auto revision=m_streakPreferences.value(QStringLiteral("revision")).toLongLong();
    if(revision<0 || revision>9007199254740990LL)return;
    QUrl url=m_cloudUrl;
    url.setPath(QStringLiteral("/api/v1/cloud/streak/preferences"));
    auto request=QNetworkRequest{url};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(10000);
    request.setRawHeader("Accept","application/json");
    request.setHeader(QNetworkRequest::ContentTypeHeader,
                      QStringLiteral("application/json"));
    authorizeCloudRequest(request);
    const auto payload=QJsonDocument{QJsonObject{
        {QStringLiteral("activity_source"),activitySource},
        {QStringLiteral("leaderboard_visible"),leaderboardVisible},
        {QStringLiteral("revision"),static_cast<double>(revision)}
    }}.toJson(QJsonDocument::Compact);
    auto* reply=m_network.put(request,payload);
    m_streakPreferencesWrite=reply;
    emit streakChanged();
    const auto viewer=m_viewerFid;
    const auto generation=m_grantGeneration;
    connect(reply,&QNetworkReply::finished,this,[this,reply,viewer,generation] {
        if(m_streakPreferencesWrite!=reply){reply->deleteLater();return;}
        m_streakPreferencesWrite.clear();
        const auto status=reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto bytes=reply->bytesAvailable()<=2048?readOpenReply(reply):QByteArray{};
        reply->deleteLater();
        if(m_viewerFid!=viewer || m_grantGeneration!=generation)return;
        const auto doc=QJsonDocument::fromJson(bytes);
        if(status==200 && doc.isObject()
           && doc.object().value(QStringLiteral("preferences")).isObject()) {
            m_streakPreferences=doc.object().value(QStringLiteral("preferences"))
                .toObject().toVariantMap();
            fetchStreakLeaderboard(m_streakLeaderboardTrack);
        } else {
            // A conflict means the account was updated on another device.
            fetchStreakPreferences();
        }
        emit streakChanged();
    });
}

void OpenProofConnectionsController::revalidateAccountSession()
{
    if(m_cloudSessionVerified)restoreAccountSession();
    else retryAccountSession();
}

void OpenProofConnectionsController::retryAccountSessionFromUser()
{
    m_accountProofAccessDenied=false;
    retryAccountSession();
}

void OpenProofConnectionsController::retryAccountSession()
{
    // Focus changes from a system Keychain dialog, the sidebar, and periodic
    // revalidation must not immediately request a denied credential again.
    if (m_accountProofAccessDenied) return;
    if (!m_viewerFid || !trustedHttpsEndpoint(m_cloudUrl)
        || m_sessionRevoking || m_sessionRequest || m_accountProofRequest
        || m_accountProofSigning || m_cloudSessionVerified) return;
#if defined(Q_OS_WASM)
    // The browser has its own IndexedDB-backed registered Farcaster signer.
    // Native Qt's signer callback cannot access it. Ask the already bound
    // browser bridge to restore a verified same-origin account session; it
    // rechecks the HttpOnly cookie and emits a scoped CSRF token only after
    // the server confirms the owner. This path also backs manual Pro/Streak
    // retries; never try an invented native WASM vault signer.
    const QByteArray browserFid = QString::number(m_viewerFid).toUtf8();
    const int browserStarted = EM_ASM_INT({
        try {
            const bridge = window.__genycasterBrowserSigning;
            return bridge && typeof bridge.retryAccountSession === 'function'
                && bridge.retryAccountSession(UTF8ToString($0,$1)) ? 1 : 0;
        } catch (_) { return 0; }
    }, browserFid.constData(), browserFid.size());
    if (browserStarted) {
        m_accountProofError.clear();
        emit stateChanged();
        return;
    }
#endif
    // A failed earlier attempt (while KEY_ADD was still unconfirmed) must not
    // make a now-active native/Farcaster signer permanently ineligible.
    m_accountProofAttempted = false;
    m_cloudDeviceAttempted = false;
    m_accountProofError.clear();
    if (!m_accountBearer.isEmpty()
        && (m_verified || m_accountBearer.startsWith("recovery.")))
        bootstrapAccountSession();
    else
        restoreAccountSession();
}

void OpenProofConnectionsController::retryProEntitlementsFromUser()
{
    m_accountProofAccessDenied=false;
    retryProEntitlements();
}

void OpenProofConnectionsController::retryProEntitlements()
{
    if (m_accountProofAccessDenied) return;
    if (!m_viewerFid || !trustedHttpsEndpoint(m_cloudUrl) || m_sessionRevoking)
        return;
    if (cloudAuthorizationReady()) {
        // A locally valid OpenProof bearer is not itself proof that the
        // account-sync service accepted it. After an entitlement 401, retry
        // through the first-party session endpoint, then signed FID proof
        // when available. Merely repeating GET entitlements loops forever.
        if (!m_cloudSessionVerified && !m_accountBearer.isEmpty()
            && (m_verified || m_accountBearer.startsWith("recovery."))) {
            m_accountProofAttempted = false;
            bootstrapAccountSession();
        } else {
            fetchProEntitlements(true);
        }
        return;
    }
    // A signed-in Farcaster user may already have a verified GenyCaster
    // HttpOnly session. Restore it before interpreting a missing Pro response
    // as Basic. This never opens a signer/approval window.
    if (m_sessionRequest || m_accountProofRequest || m_accountProofSigning)
        return;
    m_accountProofAttempted = false;
    m_cloudDeviceAttempted = false;
    m_accountProofError.clear();
    if (!m_accountBearer.isEmpty()
        && (m_verified || m_accountBearer.startsWith("recovery.")))
        bootstrapAccountSession();
    else
        retryAccountSession();
}

void OpenProofConnectionsController::fetchProPlan(const bool force)
{
    // Plan pricing is public product metadata; do not require an FID,
    // OpenProof bearer, cookie or an authorized cloud session.
    if (!trustedHttpsEndpoint(m_cloudUrl)) {
        m_proPlan.clear();
        m_proPlanFetchedAt = 0;
        m_proPlanError = QStringLiteral("price_unavailable");
        emit proPlanChanged();
        return;
    }
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (!force && !m_proPlan.isEmpty() && m_proPlanFetchedAt > 0
        && now - m_proPlanFetchedAt < 60'000)
        return;
    if (m_proPlanRequest)
        return;
    QUrl url = m_cloudUrl;
    url.setPath(QStringLiteral("/api/v1/cloud/pro/plan"));
    url.setQuery(QString{});
    QNetworkRequest request{url};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(12'000);
    request.setRawHeader("Accept", "application/json");
    auto* reply = m_network.get(request);
    m_proPlanRequest = reply;
    m_proPlanError.clear();
    emit proPlanChanged();
    connect(reply, &QNetworkReply::finished, this, [this,reply] {
        if (m_proPlanRequest != reply) { reply->deleteLater(); return; }
        m_proPlanRequest.clear();
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto bytes = reply->bytesAvailable() <= 2048 ? readOpenReply(reply) : QByteArray{};
        reply->deleteLater();
        const auto doc = QJsonDocument::fromJson(bytes);
        const auto plan = doc.isObject()
            ? doc.object().value(QStringLiteral("plan")).toObject()
            : QJsonObject{};
        const int cents = plan.value(QStringLiteral("price_usd_cents")).toInt();
        const bool valid = status == 200 && cents > 0 && cents <= 999'999
            && plan.value(QStringLiteral("period_days")).toInt() == 30
            && plan.value(QStringLiteral("chain_id")).toInt() == 8453
            && plan.value(QStringLiteral("payment_available")).isBool()
            && plan.value(QStringLiteral("billing_mode")).toString()
                == QStringLiteral("monthly_payment");
        if (valid) {
            m_proPlan = plan.toVariantMap();
            m_proPlanFetchedAt = QDateTime::currentMSecsSinceEpoch();
            m_proPlanError.clear();
        } else {
            // A stale plan can never enable a new payment quote.
            m_proPlan.clear();
            m_proPlanFetchedAt = 0;
            m_proPlanError = QStringLiteral("price_unavailable");
        }
        emit proPlanChanged();
    });
}

void OpenProofConnectionsController::fetchProEntitlements(const bool force)
{
    if (!m_viewerFid || !cloudAuthorizationReady() || !trustedHttpsEndpoint(m_cloudUrl)) {
        // Network/session restoration is not evidence of revoked membership.
        // A viewer switch resets this snapshot in clearAccountGrant().
        return;
    }
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (!force && now < m_proEntitlementsRetryAfter)
        return;
    if (!force && m_proEntitlementsFid == m_viewerFid &&
        m_proEntitlementsFetchedAt > 0 && now - m_proEntitlementsFetchedAt < 60'000)
        return;
    if (m_proEntitlementsRead) return;
    QUrl url = m_cloudUrl;
    url.setPath(QStringLiteral("/api/v1/cloud/entitlements"));
    QNetworkRequest request{url};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(14000);
    request.setRawHeader("Accept", "application/json");
    authorizeCloudRequest(request);
    auto* reply = m_network.get(request);
    m_proEntitlementsRead = reply;
    emit proEntitlementsChanged(); // QML busy indicator starts with the HTTP request.
    const auto viewer = m_viewerFid;
    const auto generation = m_grantGeneration;
    connect(reply, &QNetworkReply::finished, this, [this,reply,viewer,generation] {
        if (m_proEntitlementsRead != reply) { reply->deleteLater(); return; }
        m_proEntitlementsRead.clear();
        const auto status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto networkError = reply->error();
        const auto bytes = reply->bytesAvailable() <= 8192 ? readOpenReply(reply) : QByteArray{};
        reply->deleteLater();
        if (viewer != m_viewerFid || generation != m_grantGeneration) return;
        const auto doc = QJsonDocument::fromJson(bytes);
        bool verified = false;
        if (status == 200 && doc.isObject()
            && doc.object().value(QStringLiteral("entitlements")).isObject()) {
            const auto parsed = doc.object().value(QStringLiteral("entitlements"))
                                    .toObject().toVariantMap();
            verified = parsed.value(QStringLiteral("status")).toString()
                       == QStringLiteral("verified");
            if (verified) {
                // A new verified Basic response may revoke an earlier Pro
                // grant. An unavailable balance provider must not do so.
                m_proEntitlements = parsed;
                m_proEntitlementsFid = viewer;
            }
        }
        if (!verified && (m_proEntitlementsFid != viewer
            || m_proEntitlements.value(QStringLiteral("status")).toString()
                != QStringLiteral("verified"))) {
            m_proEntitlements = {{QStringLiteral("status"),
                                  QStringLiteral("unavailable")}};
            m_proEntitlementsFid = viewer;
        }
        // A timeout (Qt NetworkError 4), service failure or throttling is
        // unavailable evidence, not an account downgrade. Preserve the last
        // server-verified membership; back off automatic requests for one
        // minute, but allow an explicit user refresh or confirmed payment.
        if (verified || status == 401)
            m_proEntitlementsRetryAfter = 0;
        else if (networkError != QNetworkReply::NoError || status == 429
                 || status == 502 || status == 503 || status == 504
                 || status == 0)
            m_proEntitlementsRetryAfter =
                QDateTime::currentMSecsSinceEpoch() + 60'000;
        if (!verified) {
            // A rejected session is not still authenticated just because its
            // cookie was accepted on an earlier request. Invalidate only the
            // first-party cookie proof; preserve the account-scoped Pro cache
            // until another authoritative response arrives.
            if (status == 401) {
                if (m_cloudSessionVerified) {
                    m_cloudSessionVerified = false;
                    m_cloudDeviceVerified = false;
                    m_cloudDeviceAttempted = false;
                    m_cloudCsrf.clear();
                    emit stateChanged();
                }
                // On WASM a browser-owned HttpOnly cookie may have been
                // renewed after Qt's initial GET. Retry the independently
                // verified same-origin session once per owner. No infinite
                // 401 / challenge loop; subsequent retries require a click.
                if (!m_proSessionRepairAttempted) {
                    m_proSessionRepairAttempted = true;
                    QTimer::singleShot(0, this, [this, viewer, generation] {
                        if (viewer == m_viewerFid
                            && generation == m_grantGeneration
                            && !m_sessionRevoking)
                            retryProEntitlements();
                    });
                }
            }
            // No bearer, cookie, wallet address or response body in logs.
            // HTTP status differentiates a missing Genycaster session (401)
            // from an unavailable balance/eligibility provider (200).
            qWarning() << "Genycaster Pro entitlement check unavailable: HTTP"
                       << status << "network error" << static_cast<int>(networkError);
        }
        // Failed checks are retryable immediately; only server-verified
        // entitlements qualify for the normal short cache interval.
        m_proEntitlementsFetchedAt = verified
            ? QDateTime::currentMSecsSinceEpoch() : 0;
        emit proEntitlementsChanged();
    });
}

void OpenProofConnectionsController::requestProWalletChallenge(const QString& payer)
{
    if (m_proWalletRequest) return;
    static const QRegularExpression address{
        QStringLiteral("^0x[0-9a-fA-F]{40}$")};
    if (!m_viewerFid || !cloudAuthorizationReady()
        || !trustedHttpsEndpoint(m_cloudUrl)
        || !address.match(payer).hasMatch()) {
        m_proWalletError = QStringLiteral("wallet_proof_unavailable");
        emit proWalletChanged();
        return;
    }
    m_proWalletVerified = false;
    m_proWalletError.clear();
    QUrl url = m_cloudUrl;
    url.setPath(QStringLiteral("/api/v1/cloud/pro/wallet/challenge"));
    url.setQuery(QString{});
    QNetworkRequest request{url};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(12000);
    request.setHeader(QNetworkRequest::ContentTypeHeader,
                      QStringLiteral("application/json"));
    request.setRawHeader("Accept","application/json");
    authorizeCloudRequest(request);
    auto* const reply=m_network.post(request,QJsonDocument{QJsonObject{
        {QStringLiteral("address"),payer.toLower()}
    }}.toJson(QJsonDocument::Compact));
    m_proWalletRequest=reply;
    emit proWalletChanged();
    const auto viewer=m_viewerFid;
    const auto generation=m_grantGeneration;
    connect(reply,&QNetworkReply::finished,this,[this,reply,viewer,generation,payer] {
        if(m_proWalletRequest!=reply){reply->deleteLater();return;}
        m_proWalletRequest.clear();
        const int status=reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QByteArray bytes=reply->isReadable() && reply->bytesAvailable()<=4096
            ?readOpenReply(reply):QByteArray{};
        reply->deleteLater();
        if(viewer!=m_viewerFid || generation!=m_grantGeneration)return;
        const auto root=QJsonDocument::fromJson(bytes).object();
        const auto challenge=root.value(QStringLiteral("challenge")).toObject();
        const auto id=challenge.value(QStringLiteral("id")).toString();
        const auto message=challenge.value(QStringLiteral("message")).toString();
        const auto serverPayer=challenge.value(QStringLiteral("address")).toString();
        if(status==201 && id.size()==36
           && message.size()>=100 && message.size()<=2500
           && serverPayer.compare(payer,Qt::CaseInsensitive)==0) {
            m_proWalletError.clear();
            emit proWalletChanged();
            emit proWalletChallengeReady(id,message);
            return;
        }
        m_proWalletError=root.value(QStringLiteral("error")).toString(
            QStringLiteral("pro_wallet_verification_unavailable"));
        emit proWalletChanged();
    });
}

void OpenProofConnectionsController::confirmProWalletSignature(
    const QString& challengeId,const QString& signature)
{
    if(m_proWalletRequest)return;
    static const QRegularExpression idPattern{
        QStringLiteral("^[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[1-8][0-9a-fA-F]{3}-[89abAB][0-9a-fA-F]{3}-[0-9a-fA-F]{12}$")};
    static const QRegularExpression sigPattern{
        QStringLiteral("^0x[0-9a-fA-F]{130}$")};
    if(!m_viewerFid || !cloudAuthorizationReady()
       || !trustedHttpsEndpoint(m_cloudUrl)
       || !idPattern.match(challengeId).hasMatch()
       || !sigPattern.match(signature).hasMatch()) {
        m_proWalletError=QStringLiteral("invalid_wallet_proof");
        emit proWalletChanged();
        return;
    }
    QUrl url=m_cloudUrl;
    url.setPath(QStringLiteral("/api/v1/cloud/pro/wallet/verify"));
    url.setQuery(QString{});
    QNetworkRequest request{url};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(12000);
    request.setHeader(QNetworkRequest::ContentTypeHeader,
                      QStringLiteral("application/json"));
    request.setRawHeader("Accept","application/json");
    authorizeCloudRequest(request);
    auto* const reply=m_network.post(request,QJsonDocument{QJsonObject{
        {QStringLiteral("challenge_id"),challengeId},
        {QStringLiteral("signature"),signature}
    }}.toJson(QJsonDocument::Compact));
    m_proWalletRequest=reply;
    m_proWalletError.clear();
    emit proWalletChanged();
    const auto viewer=m_viewerFid;
    const auto generation=m_grantGeneration;
    connect(reply,&QNetworkReply::finished,this,[this,reply,viewer,generation] {
        if(m_proWalletRequest!=reply){reply->deleteLater();return;}
        m_proWalletRequest.clear();
        const auto status=reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QByteArray bytes=reply->isReadable() && reply->bytesAvailable()<=4096
            ?readOpenReply(reply):QByteArray{};
        reply->deleteLater();
        if(viewer!=m_viewerFid || generation!=m_grantGeneration)return;
        const auto root=QJsonDocument::fromJson(bytes).object();
        if(status==200 && root.value(QStringLiteral("wallet")).toObject()
            .value(QStringLiteral("verified")).toBool()) {
            m_proWalletVerified=true;
            m_proWalletError.clear();
            emit proWalletChanged();
            emit proWalletVerificationCompleted();
        }else{
            m_proWalletVerified=false;
            m_proWalletError=root.value(QStringLiteral("error")).toString(
                QStringLiteral("wallet_proof_unavailable"));
            emit proWalletChanged();
        }
    });
}

void OpenProofConnectionsController::requestProPaymentQuote(const QString& asset)
{
    if (m_proBillingRequest) return;
    if (asset != QStringLiteral("GENY") && asset != QStringLiteral("USDC")) {
        m_proBillingError = QStringLiteral("unsupported_payment_asset");
        emit proBillingChanged();
        return;
    }
    if (!m_viewerFid || !cloudAuthorizationReady() || !trustedHttpsEndpoint(m_cloudUrl)) {
        m_proBillingError = QStringLiteral("authentication_required");
        emit proBillingChanged();
        return;
    }
    QUrl url = m_cloudUrl;
    url.setPath(QStringLiteral("/api/v1/cloud/pro/quote"));
    QNetworkRequest request{url};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(18000);
    request.setRawHeader("Content-Type", "application/json");
    request.setRawHeader("Accept", "application/json");
    authorizeCloudRequest(request);
    auto* reply = m_network.post(request,
        QJsonDocument{QJsonObject{{QStringLiteral("asset"), asset}}}
            .toJson(QJsonDocument::Compact));
    m_proBillingRequest = reply;
    m_proBillingError.clear();
    emit proBillingChanged();
    const auto viewer = m_viewerFid;
    const auto generation = m_grantGeneration;
    connect(reply, &QNetworkReply::finished, this, [this,reply,viewer,generation,asset] {
        if (m_proBillingRequest != reply) { reply->deleteLater(); return; }
        m_proBillingRequest.clear();
        const auto status=reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto bytes=reply->bytesAvailable() <= 8192 ? readOpenReply(reply) : QByteArray{};
        reply->deleteLater();
        if (viewer!=m_viewerFid || generation!=m_grantGeneration) return;
        const auto doc=QJsonDocument::fromJson(bytes);
        const auto root=doc.object();
        const auto quote=root.value(QStringLiteral("quote")).toObject();
        if (status==201 && !quote.isEmpty()
            && quote.value(QStringLiteral("chain_id")).toInt()==8453
            && quote.value(QStringLiteral("asset")).toString() == asset
            && quote.value(QStringLiteral("amount_base_units")).isString()
            && quote.value(QStringLiteral("treasury")).isString()) {
            m_proQuote=quote.toVariantMap();
            m_proQuoteFid=viewer;
            m_proBillingError.clear();
        } else {
            m_proBillingError=root.value(QStringLiteral("error")).toString(
                QStringLiteral("billing_unavailable"));
        }
        emit proBillingChanged();
    });
}

void OpenProofConnectionsController::verifyProPayment(const QString& transactionHash)
{
    const QString quoteId=m_proQuoteFid==m_viewerFid
        ?m_proQuote.value(QStringLiteral("id")).toString():QString{};
    verifyProPaymentForQuote(quoteId,transactionHash);
}

void OpenProofConnectionsController::verifyProPaymentForQuote(
    const QString& quoteId, const QString& transactionHash)
{
    if (m_proBillingRequest) return;
    static const QRegularExpression hashPattern{
        QStringLiteral("^0x[0-9a-fA-F]{64}$")};
    const QString hash=transactionHash.trimmed().toLower();
    if (hash != m_pendingProPaymentHash || quoteId != m_pendingProPaymentQuoteId) {
        m_pendingProPaymentHash=hash;
        m_pendingProPaymentQuoteId=quoteId;
        m_proPaymentChecks=0;
    }
    m_proPaymentPoll.stop();
    if (!m_viewerFid || !cloudAuthorizationReady() || !trustedHttpsEndpoint(m_cloudUrl)
        || quoteId.isEmpty() || !hashPattern.match(hash).hasMatch()) {
        m_proBillingError=QStringLiteral("invalid_payment_reference");
        emit proBillingChanged();
        return;
    }
    QUrl url=m_cloudUrl;
    url.setPath(QStringLiteral("/api/v1/cloud/pro/verify"));
    QNetworkRequest request{url};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(24000);
    request.setRawHeader("Content-Type","application/json");
    request.setRawHeader("Accept","application/json");
    authorizeCloudRequest(request);
    const QJsonObject data{
        {QStringLiteral("quote_id"),quoteId},
        {QStringLiteral("tx_hash"),hash}
    };
    auto* reply=m_network.post(request,QJsonDocument{data}.toJson(QJsonDocument::Compact));
    m_proBillingRequest=reply;
    m_proBillingError.clear();
    emit proBillingChanged();
    const auto viewer=m_viewerFid;
    const auto generation=m_grantGeneration;
    connect(reply,&QNetworkReply::finished,this,[this,reply,viewer,generation] {
        if (m_proBillingRequest != reply) { reply->deleteLater(); return; }
        m_proBillingRequest.clear();
        const int status=reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QByteArray bytes=reply->bytesAvailable()<=8192 ? readOpenReply(reply):QByteArray{};
        reply->deleteLater();
        if (viewer!=m_viewerFid || generation!=m_grantGeneration) return;
        const auto doc=QJsonDocument::fromJson(bytes);
        const auto root=doc.object();
        if (status==200 && root.value(QStringLiteral("entitlements")).isObject()) {
            m_proPaymentPoll.stop();
            m_pendingProPaymentHash.clear();
            m_pendingProPaymentQuoteId.clear();
            m_proPaymentChecks=0;
            m_proQuote.clear();
            m_proQuoteFid=viewer;
            m_proBillingError.clear();
            // Invalidate the short membership cache, never grant from a local
            // transaction hash. Only a fresh server response can enable Pro.
            m_proEntitlementsFetchedAt=0;
            fetchProEntitlements(true);
        } else {
            m_proBillingError=root.value(QStringLiteral("error")).toString(
                QStringLiteral("billing_verification_unavailable"));
            if ((status==202 || status==503) && !m_pendingProPaymentHash.isEmpty() &&
                ++m_proPaymentChecks < 80)
                m_proPaymentPoll.start(7000);
        }
        emit proBillingChanged();
    });
}

void OpenProofConnectionsController::fetchGenyAssets(const bool force)
{
    if (!m_viewerFid || !cloudAuthorizationReady() || !trustedHttpsEndpoint(m_cloudUrl)) {
        m_genyAssets.clear();
        m_genyAssetsFid = 0;
        emit genyAssetsChanged();
        return;
    }
    const auto now = QDateTime::currentMSecsSinceEpoch();
    if (!force && m_genyAssetsFid == m_viewerFid
        && m_genyAssetsFetchedAt > 0 && now - m_genyAssetsFetchedAt < 60000) return;
    if (m_genyAssetsRead) return;
    QUrl url = m_cloudUrl;
    url.setPath(QStringLiteral("/api/v1/cloud/geny/assets"));
    QNetworkRequest request{url};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(20000);
    request.setRawHeader("Accept", "application/json");
    authorizeCloudRequest(request);
    auto* reply = m_network.get(request);
    m_genyAssetsRead = reply;
    const auto viewer = m_viewerFid;
    const auto generation = m_grantGeneration;
    m_genyAssets = QVariantMap{
        {QStringLiteral("loading"), true},
        {QStringLiteral("wallets"), QVariantList{}},
        {QStringLiteral("addresses"), QVariantList{}}
    };
    m_genyAssetsFid = viewer;
    emit genyAssetsChanged();
    connect(reply, &QNetworkReply::finished, this, [this, reply, viewer, generation] {
        if (m_genyAssetsRead != reply) { reply->deleteLater(); return; }
        m_genyAssetsRead.clear();
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QByteArray bytes = reply->bytesAvailable() <= 32768 ? readOpenReply(reply) : QByteArray{};
        reply->deleteLater();
        if (viewer != m_viewerFid || generation != m_grantGeneration) return;
        m_genyAssets = QVariantMap{
            {QStringLiteral("loading"), false},
            {QStringLiteral("available"), false},
            {QStringLiteral("wallets"), QVariantList{}},
            {QStringLiteral("addresses"), QVariantList{}},
            {QStringLiteral("error"), QStringLiteral("Balance check unavailable")}
        };
        const auto doc = QJsonDocument::fromJson(bytes);
        if (status == 200 && doc.isObject() &&
            doc.object().value(QStringLiteral("holding")).isObject()) {
            const auto parsed = doc.object().value(QStringLiteral("holding")).toObject().toVariantMap();
            const auto statusCode = parsed.value(QStringLiteral("status")).toString();
            if (statusCode == QStringLiteral("verified") ||
                statusCode == QStringLiteral("unavailable")) {
                m_genyAssets = parsed;
                m_genyAssets.insert(QStringLiteral("loading"), false);
            }
        }
        m_genyAssetsFid = viewer;
        m_genyAssetsFetchedAt = QDateTime::currentMSecsSinceEpoch();
        emit genyAssetsChanged();
    });
}

void OpenProofConnectionsController::fetchStreakLeaderboard(const QString& track)
{
    if(track!=QStringLiteral("activity") && track!=QStringLiteral("creator"))return;
    if(!trustedHttpsEndpoint(m_cloudUrl))return;
    cancelNetworkReply(m_streakLeaderboardRead,this);
    QUrl url=m_cloudUrl;
    url.setPath(QStringLiteral("/api/v1/cloud/streak/leaderboard"));
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("track"),track);
    url.setQuery(query);
    auto request=QNetworkRequest{url};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(30000);
    request.setRawHeader("Accept","application/json");
    // The ranking is public. No account token or membership is required.
    auto* reply=m_network.get(request);
    m_streakLeaderboardRead=reply;
    m_streakLeaderboardTrack=track;
    m_streakLeaderboard.clear();
    emit streakChanged();
    const auto viewer=m_viewerFid;
    const auto generation=m_grantGeneration;
    connect(reply,&QNetworkReply::finished,this,[this,reply,viewer,generation] {
        if(m_streakLeaderboardRead!=reply){reply->deleteLater();return;}
        m_streakLeaderboardRead.clear();
        const auto status=reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto bytes=reply->bytesAvailable()<=65536?readOpenReply(reply):QByteArray{};
        reply->deleteLater();
        if(m_viewerFid!=viewer || m_grantGeneration!=generation)return;
        const auto doc=QJsonDocument::fromJson(bytes);
        if(status==200 && doc.isObject() &&
           doc.object().value(QStringLiteral("leaders")).isArray())
            m_streakLeaderboard=doc.object().value(QStringLiteral("leaders"))
                .toArray().toVariantList();
        emit streakChanged();
    });
}

void OpenProofConnectionsController::fetchStreak()
{
    if (!m_viewerFid || !cloudAuthorizationReady()
        || !trustedHttpsEndpoint(m_cloudUrl) || m_streakWrite
        || m_streakRead) return;
    QUrl url=m_cloudUrl;
    url.setPath(QStringLiteral("/api/v1/cloud/streak"));
    auto request=QNetworkRequest{url};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(9000);
    request.setRawHeader("Accept","application/json");
    authorizeCloudRequest(request);
    auto* reply=m_network.get(request);
    m_streakRead=reply;
    m_streakFetchedAtMs=QDateTime::currentMSecsSinceEpoch();
    m_streakError.clear();
    emit streakChanged();
    const auto viewer=m_viewerFid;
    const auto generation=m_grantGeneration;
    connect(reply,&QNetworkReply::finished,this,[this,reply,viewer,generation] {
        if(m_streakRead!=reply){reply->deleteLater();return;}
        m_streakRead.clear();
        const auto status=reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto bytes=reply->bytesAvailable()<=8192?readOpenReply(reply):QByteArray{};
        reply->deleteLater();
        if(viewer!=m_viewerFid || generation!=m_grantGeneration)return;
        const auto doc=QJsonDocument::fromJson(bytes);
        if(status==200 && doc.isObject()
            && doc.object().value(QStringLiteral("streak")).isObject()) {
            m_streak=doc.object().value(QStringLiteral("streak")).toObject().toVariantMap();
            // Only store a server-validated, account-scoped public snapshot.
            if (m_settings)
                m_settings->setValue(QStringLiteral("streak/snapshot/%1").arg(viewer), m_streak);
            m_streakError.clear();
        } else {
            m_streakError=QStringLiteral("Streak is temporarily unavailable.");
        }
        emit streakChanged();
    });
}

void OpenProofConnectionsController::recordStreakCast(const QString& hash)
{
    static const QRegularExpression castHash{QStringLiteral("^0x[0-9a-fA-F]{40}$")};
    if(!castHash.match(hash).hasMatch() || !m_viewerFid || !m_settings)return;
    const QString normalized=hash.toLower();
    if(!m_pendingStreakCasts.contains(normalized)) {
        // Indexing can lag behind protocol confirmation. Persist the exact
        // verified-publish hash before attempting the account API write.
        m_pendingStreakCasts.push_back(normalized);
        while(m_pendingStreakCasts.size()>64)m_pendingStreakCasts.removeFirst();
        m_settings->setValue(QStringLiteral("streak/outbox/%1").arg(m_viewerFid),
                             m_pendingStreakCasts);
        m_settings->sync();
    }
    pumpStreakWrites();
}

void OpenProofConnectionsController::pumpStreakWrites()
{
    if(!m_viewerFid || m_pendingStreakCasts.isEmpty() || m_streakWrite
       || !cloudAuthorizationReady() || !trustedHttpsEndpoint(m_cloudUrl))return;
    const QString hash=m_pendingStreakCasts.first();
    QUrl url=m_cloudUrl;
    url.setPath(QStringLiteral("/api/v1/cloud/streak/cast"));
    auto request=QNetworkRequest{url};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(12'000);
    request.setRawHeader("Accept","application/json");
    request.setHeader(QNetworkRequest::ContentTypeHeader,QStringLiteral("application/json"));
    authorizeCloudRequest(request);
    const auto payload=QJsonDocument{QJsonObject{
        {QStringLiteral("cast_hash"),hash}
    }}.toJson(QJsonDocument::Compact);
    auto* reply=m_network.put(request,payload);
    m_streakWrite=reply;
    emit streakChanged();
    const auto viewer=m_viewerFid;
    const auto generation=m_grantGeneration;
    connect(reply,&QNetworkReply::finished,this,[this,reply,viewer,generation,hash] {
        if(m_streakWrite!=reply){reply->deleteLater();return;}
        m_streakWrite.clear();
        const auto status=reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto bytes=reply->bytesAvailable()<=8192?readOpenReply(reply):QByteArray{};
        reply->deleteLater();
        if(viewer!=m_viewerFid || generation!=m_grantGeneration)return;
        const auto doc=QJsonDocument::fromJson(bytes);
        const bool accepted=status==200 && doc.isObject()
            && doc.object().value(QStringLiteral("streak")).isObject();
        if(accepted || status==400 || status==409) {
            if(accepted) {
                m_streak=doc.object().value(QStringLiteral("streak")).toObject().toVariantMap();
                if (m_settings)
                    m_settings->setValue(QStringLiteral("streak/snapshot/%1").arg(viewer), m_streak);
                m_streakError.clear();
            } else {
                m_streakError=QStringLiteral("Unable to record this streak cast.");
            }
            // Success or a permanent malformed/conflicting write must never
            // block later casts queued while the network was unavailable.
            m_pendingStreakCasts.removeAll(hash);
            if(m_settings) {
                m_settings->setValue(QStringLiteral("streak/outbox/%1").arg(m_viewerFid),
                                     m_pendingStreakCasts);
                m_settings->sync();
            }
            m_streakRetryDelayMs=10'000;
            emit streakChanged();
            pumpStreakWrites();
            return;
        }
        m_streakError=status==422
            ? QStringLiteral("Cast confirmation is pending on the network.")
            : QStringLiteral("Streak update is temporarily unavailable.");
        emit streakChanged();
        // Retry after either provider indexes the cast; never award locally.
        const int delay=m_streakRetryDelayMs;
        m_streakRetryDelayMs=std::min(m_streakRetryDelayMs*2,120'000);
        QTimer::singleShot(delay,this,[this,viewer,generation] {
            if(viewer==m_viewerFid && generation==m_grantGeneration)
                pumpStreakWrites();
        });
    });
}

void OpenProofConnectionsController::fetchProfileStatus(const QString& fidText,
                                                        const QString& network)
{
    bool valid=false;
    const qulonglong profileFid=fidText.toULongLong(&valid);
    if(!valid || profileFid==0
       || (network!=QStringLiteral("farcaster") && network!=QStringLiteral("hypersnap"))
       || (network==QStringLiteral("hypersnap") && profileFid<4'294'967'296ULL)
       || !trustedHttpsEndpoint(m_cloudUrl) || m_profileStatusWrite) return;
    cancelNetworkReply(m_profileStatusRead, this);
    // Retain the last confirmed state for the SAME FID while refreshing.
    // A temporary timeout must never erase a successfully saved status.
    if(m_profileStatusFid!=profileFid || m_profileStatusNetwork!=network) {
        m_profileStatus.clear();
        m_profileStatusRevision=0;
    }
    m_profileStatusFid=profileFid;
    m_profileStatusNetwork=network;
    m_profileStatusError.clear();
    QUrl url=m_cloudUrl;
    url.setPath(QStringLiteral("/api/v1/cloud/profile_status"));
    auto request=QNetworkRequest{url};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(9'000);
    request.setRawHeader("Accept","application/json");
    if(profileFid==m_viewerFid && network==m_viewerNetwork
       && cloudAuthorizationReady())
        authorizeCloudRequest(request);
    else {
        QUrlQuery query;
        query.addQueryItem(QStringLiteral("fid"),fidText);
        query.addQueryItem(QStringLiteral("network"),network);
        url.setQuery(query);
        request.setUrl(url);
    }
    auto* reply=m_network.get(request);
    m_profileStatusRead=reply;
    emit profileStatusChanged();
    const auto generation=m_grantGeneration;
    connect(reply,&QNetworkReply::finished,this,[this,reply,profileFid,network,generation]{
        // An aborted/superseded GET must not clear the newer result or show
        // an error after another read has replaced it.
        if(m_profileStatusRead!=reply) {
            reply->deleteLater();
            return;
        }
        m_profileStatusRead=nullptr;
        const int code=reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto data=reply->bytesAvailable()<=4096?readOpenReply(reply):QByteArray{};
        reply->deleteLater();
        if(m_profileStatusFid!=profileFid || m_profileStatusNetwork!=network
           || generation!=m_grantGeneration)return;
        const auto doc=QJsonDocument::fromJson(data);
        const auto item=doc.object().value(QStringLiteral("item"));
        if(code==200 && doc.isObject() && (item.isNull() || item.isObject())){
            m_profileStatus=item.isObject()?item.toObject().toVariantMap():QVariantMap{};
            bool valid=false;
            m_profileStatusRevision=m_profileStatus.value(QStringLiteral("revision"))
                .toString().toLongLong(&valid);
            if(!valid)m_profileStatusRevision=0;
            m_profileStatusError.clear();
        } else {
            m_profileStatusError=QStringLiteral("Status is temporarily unavailable.");
        }
        emit profileStatusChanged();
    });
}

void OpenProofConnectionsController::saveProfileStatus(
    const QString& mood,const QString& note,bool visible)
{
    static const QSet<QString> moods={
        QStringLiteral("none"),QStringLiteral("available"),QStringLiteral("busy"),
        QStringLiteral("idle"),QStringLiteral("away"),QStringLiteral("focusing"),QStringLiteral("creating"),
        QStringLiteral("dnd"),QStringLiteral("custom")
    };
    if(!moods.contains(mood) || note.size()>72 || !m_viewerFid ||
       m_profileStatusFid!=m_viewerFid || m_profileStatusNetwork!=m_viewerNetwork
       || !cloudAuthorizationReady() ||
       !trustedHttpsEndpoint(m_cloudUrl) || m_profileStatusWrite ||
       m_profileStatusRead || (mood==QStringLiteral("custom") && note.trimmed().isEmpty())) {
        m_profileStatusError=QStringLiteral("Status cannot be saved until account verification is ready.");
        emit profileStatusChanged();
        emit profileStatusSaveFinished(false,m_profileStatusError);
        return;
    }
    QUrl url=m_cloudUrl;
    url.setPath(QStringLiteral("/api/v1/cloud/profile_status"));
    auto request=QNetworkRequest{url};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(9'000);
    request.setRawHeader("Accept","application/json");
    request.setHeader(QNetworkRequest::ContentTypeHeader,QStringLiteral("application/json"));
    authorizeCloudRequest(request);
    const QJsonObject data{
        {QStringLiteral("mood"),mood},
        {QStringLiteral("note"),note.trimmed()},
        {QStringLiteral("visible"),visible},
        {QStringLiteral("revision"),static_cast<double>(m_profileStatusRevision)}
    };
    auto* reply=m_network.put(request,QJsonDocument{data}.toJson(QJsonDocument::Compact));
    m_profileStatusWrite=reply;
    m_profileStatusError.clear();
    emit profileStatusChanged();
    const auto generation=m_grantGeneration;
    const auto viewer=m_viewerFid;
    connect(reply,&QNetworkReply::finished,this,[this,reply,generation,viewer]{
        if(m_profileStatusWrite==reply)m_profileStatusWrite=nullptr;
        const auto code=reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto bytes=reply->bytesAvailable()<=4096?readOpenReply(reply):QByteArray{};
        reply->deleteLater();
        if(generation!=m_grantGeneration || viewer!=m_viewerFid)return;
        const auto doc=QJsonDocument::fromJson(bytes);
        const auto item=doc.object().value(QStringLiteral("item"));
        const bool saved=code==200 && item.isObject()
            && reply->error()==QNetworkReply::NoError;
        if(saved){
            m_profileStatus=item.toObject().toVariantMap();
            m_profileStatusRevision=m_profileStatus.value(QStringLiteral("revision"))
                .toString().toLongLong();
            m_profileStatusError.clear();
        } else {
            m_profileStatusError=code==409
                ?QStringLiteral("This status changed on another device. Review your selection and save again.")
                :code==401 || code==403
                    ?QStringLiteral("Your account session has expired. Sign in again to save your status.")
                    :QStringLiteral("Could not save status. Your selection has not changed. Please try again.");
        }
        emit profileStatusChanged();
        // A profileStatusChanged event also fires for GETs and in-flight PUTs.
        // Only this terminal result may dismiss the editor.
        emit profileStatusSaveFinished(saved,m_profileStatusError);
        if(!saved && code==409)
            QMetaObject::invokeMethod(this,[this,viewer]{
                if(m_viewerFid==viewer)
                    fetchProfileStatus(QString::number(viewer),
                        m_accountSubject.startsWith(QStringLiteral("hypersnap:"))
                            ?QStringLiteral("hypersnap"):QStringLiteral("farcaster"));
            },Qt::QueuedConnection);
    });
}

void OpenProofConnectionsController::fetchPublicProfileExtras(
    const QString& fid, const QString& network)
{
    bool valid=false;
    const auto numeric=fid.toULongLong(&valid);
    if(!valid || numeric==0
       || (network!=QStringLiteral("farcaster") && network!=QStringLiteral("hypersnap"))
       || (network==QStringLiteral("hypersnap") && numeric<4'294'967'296ULL)
       || !trustedHttpsEndpoint(m_cloudUrl))return;
    cancelNetworkReply(m_publicProfileExtrasRead,this);
    m_publicProfileExtras.clear();
    m_publicProfileExtrasFid=fid;
    m_publicProfileExtrasNetwork=network;
    QUrl url=m_cloudUrl;
    url.setPath(QStringLiteral("/api/v1/cloud/profile_extras"));
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("fid"),fid);
    query.addQueryItem(QStringLiteral("network"),network);
    url.setQuery(query);
    auto request=QNetworkRequest{url};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(9000);
    request.setRawHeader("Accept","application/json");
    auto* reply=m_network.get(request);
    m_publicProfileExtrasRead=reply;
    emit publicProfileExtrasChanged();
    const auto generation=m_grantGeneration;
    connect(reply,&QNetworkReply::finished,this,[this,reply,fid,network,generation] {
        if(m_publicProfileExtrasRead!=reply) {reply->deleteLater();return;}
        m_publicProfileExtrasRead=nullptr;
        const int status=reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto bytes=reply->bytesAvailable()<=8192?readOpenReply(reply):QByteArray{};
        reply->deleteLater();
        if(m_publicProfileExtrasFid!=fid || m_publicProfileExtrasNetwork!=network
           || generation!=m_grantGeneration)return;
        const auto doc=QJsonDocument::fromJson(bytes);
        const auto item=doc.object().value(QStringLiteral("item"));
        if(status==200 && doc.isObject()
            && (item.isNull() || item.isObject())) {
            if(item.isObject() && item.toObject().value(QStringLiteral("fid")).toString()==fid
               && item.toObject().value(QStringLiteral("network")).toString()==network)
                m_publicProfileExtras=item.toObject().toVariantMap();
            else m_publicProfileExtras.clear();
        }
        emit publicProfileExtrasChanged();
    });
}

void OpenProofConnectionsController::fetchCloudProfileExtras()
{
    sendCloudProfileRequest(false);
}

void OpenProofConnectionsController::pushCloudProfileExtras(const QVariantMap& fields)
{
    sendCloudProfileRequest(true, fields);
}

void OpenProofConnectionsController::sendCloudProfileRequest(
    const bool upload, const QVariantMap& fields)
{
    // A previously restored FID, local profile or opaque recovery ticket is
    // not a cloud-authentication grant. Only a freshly FID-verified OpenProof
    // bearer can access account-owned private state.
    if (!m_cloudServiceAvailable) {
        m_cloudError = QStringLiteral("Account data service is unavailable. Your local edits are preserved.");
        emit cloudStateChanged();
        return;
    }
    if (!m_viewerFid || !cloudAuthorizationReady() || m_cloudRequest) {
        m_cloudError = QStringLiteral("Account data is temporarily unavailable. Local edits are preserved.");
        emit cloudStateChanged();
        return;
    }
    if (!trustedHttpsEndpoint(m_cloudUrl)
        || m_cloudUrl.path() != QStringLiteral("/api/v1/cloud/profile_extras")
        || m_cloudUrl.hasQuery()) {
        m_cloudError = QStringLiteral("Account data service is not configured.");
        emit cloudStateChanged();
        return;
    }
    auto request = QNetworkRequest{m_cloudUrl};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(9'000);
    request.setRawHeader("Accept", "application/json");
    authorizeCloudRequest(request);
    QNetworkReply* reply{};
    if (upload) {
        auto payload = QJsonObject::fromVariantMap(fields);
        // The caller cannot choose a different owner or choose its own
        // expected revision. The server independently authenticates identity.
        payload.remove(QStringLiteral("issuer"));
        payload.remove(QStringLiteral("subject"));
        payload.remove(QStringLiteral("identity_id"));
        payload[QStringLiteral("revision")] = m_cloudRevision;
        payload[QStringLiteral("publicly_visible")] = false;
        const auto body = QJsonDocument{payload}.toJson(QJsonDocument::Compact);
        if (body.size() > 20 * 1024) {
            m_cloudError = QStringLiteral("Profile details exceed the storage limit.");
            emit cloudStateChanged();
            return;
        }
        request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
        reply = m_network.put(request, body);
    } else {
        reply = m_network.get(request);
    }
    m_cloudRequest = reply;
    m_cloudError.clear();
    const auto generation = m_grantGeneration;
    emit cloudStateChanged();
    connect(reply, &QNetworkReply::finished, this,
            [this, reply, generation, upload] {
        if (generation != m_grantGeneration) {
            reply->deleteLater();
            return;
        }
        if (m_cloudRequest == reply) m_cloudRequest = nullptr;
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QByteArray bytes = reply->bytesAvailable() <= 24 * 1024
            ? readOpenReply(reply) : QByteArray{};
        reply->deleteLater();
        const auto doc = QJsonDocument::fromJson(bytes);
        if (status == 409) {
            m_cloudError = QStringLiteral(
                "Another device saved newer profile details. Your local edits remain preserved.");
            // Immediately retrieve the winning revision so the UI can
            // reconcile the pending edit; do not wait for the next poll.
            QMetaObject::invokeMethod(this, [this] { fetchCloudProfileExtras(); },
                                      Qt::QueuedConnection);
        } else if (status == 400 || status == 413) {
            m_cloudError = QStringLiteral(
                "Profile details were rejected. Check the selected category, role and links.");
        } else if (status == 401 || status == 403) {
            m_cloudError = QStringLiteral("Your account authorization is unavailable. Local edits are preserved.");
        } else if (status == 503 || status == 404 || status == 0) {
            m_cloudError = QStringLiteral("Account data service is temporarily unavailable. Local edits are preserved.");
        } else if (status != 200 || !doc.isObject()) {
            m_cloudError = QStringLiteral("Could not save profile details to your account.");
        } else {
            const auto item = doc.object().value(QStringLiteral("item"));
            if (item.isObject()) {
                const auto object = item.toObject();
                const int revision = object.value(QStringLiteral("revision")).toInt();
                if (revision > 0
                    && object.value(QStringLiteral("links")).isArray()
                    && object.value(QStringLiteral("profession")).isString()
                    && object.value(QStringLiteral("category")).isString()) {
                    m_cloudRevision = revision;
                    m_cloudError.clear();
                    const QVariantMap confirmedFields = object.toVariantMap();
                    m_cloudProfileExtras=confirmedFields;
                    if (upload) emit cloudProfileExtrasSaved(confirmedFields);
                    else emit cloudProfileExtrasReceived(confirmedFields);
                } else {
                    m_cloudError = QStringLiteral("Account data service returned invalid profile details.");
                }
            } else if (!upload && item.isNull()) {
                m_cloudRevision = 0;
                m_cloudProfileExtras.clear();
                m_cloudError.clear();
                emit cloudProfileExtrasReceived({});
            } else {
                m_cloudError = QStringLiteral("Account data service returned an invalid response.");
            }
        }
        emit cloudStateChanged();
    });
}

QString OpenProofConnectionsController::recoveryGatewayOrigin() const
{
    if (!trustedHttpsEndpoint(m_gatewayUrl)) return {};
    return m_gatewayUrl.adjusted(QUrl::RemovePath | QUrl::RemoveQuery)
        .toString(QUrl::FullyEncoded);
}
QString OpenProofConnectionsController::identityIssuer() const
{
    return trustedHttpsEndpoint(m_issuerUrl) ? m_issuerUrl.toString(QUrl::FullyEncoded) : QString{};
}

void OpenProofConnectionsController::refresh()
{
    if (m_loading) return;
    if (!trustedHttpsEndpoint(m_catalogUrl)) {
        m_error = QStringLiteral("OpenProof provider-catalog URL is not configured securely.");
        emit stateChanged();
        return;
    }
    m_loading = true;
    m_error.clear();
    emit stateChanged();
    QNetworkRequest request{m_catalogUrl};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(10'000);
    request.setRawHeader("Accept", "application/json");
    auto* reply = m_network.get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        m_loading = false;
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const bool ok = reply->error() == QNetworkReply::NoError
            && status == 200 && reply->bytesAvailable() <= 32 * 1024;
        const QByteArray payload = ok ? readOpenReply(reply) : QByteArray{};
        reply->deleteLater();
        const QStringList latest = parseProviderCatalog(payload);
        // Catalog availability is informational, not an account operation
        // failure: don't flash a red warning or clear a real auth error.
        m_catalogFallback = latest.isEmpty();
        if (!latest.isEmpty()) m_providers = latest;
        emit stateChanged();
    });
}

QStringList OpenProofConnectionsController::parseProviderCatalog(const QByteArray& json)
{
    if (json.size() > 32 * 1024 || json.isEmpty()) return {};
    QJsonParseError error{};
    const auto doc = QJsonDocument::fromJson(json, &error);
    if (error.error != QJsonParseError::NoError || !doc.isObject()) return {};
    const auto object = doc.object();
    // The public OpenProof endpoint includes both arrays; the optional
    // first-party Genycaster API may already merge them into "providers".
    if (!object.value(QStringLiteral("providers")).isArray()
        || (object.contains(QStringLiteral("challenge_providers"))
            && !object.value(QStringLiteral("challenge_providers")).isArray())) return {};
    QStringList result{};
    for (const auto* key : {"providers", "challenge_providers"}) {
        for (const auto& entry : object.value(QString::fromLatin1(key)).toArray()) {
            if (!entry.isString()) continue;
            const QString provider = entry.toString();
            if (QStringList{QStringLiteral("x"), QStringLiteral("github"),
                            QStringLiteral("linkedin"), QStringLiteral("telegram")}
                    .contains(provider) && !result.contains(provider)) {
                result.push_back(provider);
            }
        }
    }
    // Local password and passkey management belong to account settings,
    // not the social/external identity picker.
    result.sort(Qt::CaseInsensitive);
    return result;
}

void OpenProofConnectionsController::refreshAccountConnectionsSnapshot()
{
    if (!m_viewerFid || !m_cloudSessionVerified || !m_cloudServiceAvailable
        || m_accountConnectionsRequest || !trustedHttpsEndpoint(m_cloudUrl))
        return;
    QUrl url=m_cloudUrl;
    url.setPath(QStringLiteral("/api/v1/cloud/connections"));
    auto request=QNetworkRequest{url};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(9000);
    request.setRawHeader("Accept","application/json");
    authorizeCloudRequest(request);
    auto* reply=m_network.get(request);
    m_accountConnectionsRequest=reply;
    const auto viewer=m_viewerFid;
    const auto generation=m_grantGeneration;
    connect(reply,&QNetworkReply::finished,this,[this,reply,viewer,generation] {
        if(m_accountConnectionsRequest==reply)m_accountConnectionsRequest=nullptr;
        const auto status=reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto body=reply->bytesAvailable()<=32768?readOpenReply(reply):QByteArray{};
        reply->deleteLater();
        if(viewer!=m_viewerFid || generation!=m_grantGeneration
           || status!=200)return;
        const auto parsed=QJsonDocument::fromJson(body);
        if(!parsed.isObject() || !parsed.object().value(QStringLiteral("items")).isArray())return;
        const auto items=parsed.object().value(QStringLiteral("items")).toArray();
        QVariantList current;
        QSet<QString> providers;
        bool serverVerifiedFarcaster=false;
        for(const auto& raw : items) {
            if(!raw.isObject())continue;
            const auto row=raw.toObject();
            const auto provider=row.value(QStringLiteral("provider")).toString();
            const auto confirmed=row.value(QStringLiteral("last_confirmed_at"));
            // Only an OpenProof-confirmed row, never an owner-authored
            // portable label, may appear as a linked network.
            if(!confirmed.isString() || confirmed.toString().isEmpty())continue;
            if(provider==QStringLiteral("farcaster")) {
                serverVerifiedFarcaster=true;
                continue;
            }
            if(!m_providers.contains(provider) || providers.contains(provider))continue;
            providers.insert(provider);
            current.push_back(QVariantMap{
                {QStringLiteral("provider"),provider},
                // Informational marker, never a provider OAuth subject.
                {QStringLiteral("subject"),QStringLiteral("server-confirmed:")+provider},
                {QStringLiteral("displayName"),row.value(QStringLiteral("display_name")).toString()},
                {QStringLiteral("username"),row.value(QStringLiteral("preferred_username")).toString()},
                {QStringLiteral("profileUrl"),row.value(QStringLiteral("provider_profile_url")).toString()},
                {QStringLiteral("manualProfileUrl"),row.value(QStringLiteral("manual_profile_url")).toString()}
            });
        }
        if(m_verified) {
            // Another signed-in device may have disconnected a provider
            // since our last OpenProof read. When the database contains a
            // server-refreshed Farcaster identity, retire only the missing
            // public social badges; retain original OpenProof subjects for
            // remaining links and never synthesize authorization from SQL.
            if(!serverVerifiedFarcaster || m_actionBusy || !m_pendingProvider.isEmpty())
                return;
            QVariantList retained;
            QSet<QString> alreadyPresent;
            for(const auto& value:m_connections) {
                auto item=value.toMap();
                const auto provider=item.value(QStringLiteral("provider")).toString();
                if(!m_providers.contains(provider) || providers.contains(provider)) {
                    // Keep the original OAuth subject; confirmed account
                    // metadata may enrich missing display-only fields.
                    for(const auto& confirmed:current) {
                        const auto row=confirmed.toMap();
                        if(row.value(QStringLiteral("provider")).toString()!=provider)
                            continue;
                        for(const auto* field:{"username","profileUrl"}) {
                            const auto key=QString::fromLatin1(field);
                            if(item.value(key).toString().isEmpty()
                               && !row.value(key).toString().isEmpty())
                                item.insert(key,row.value(key));
                        }
                        break;
                    }
                    retained.push_back(item);
                    alreadyPresent.insert(provider);
                }
            }
            // A provider linked on another device may exist in the canonical
            // confirmed database even when the local OpenProof read predates
            // that link. Add display-only confirmed identities; never treat
            // server-confirmed:* labels as OAuth subjects for mutations.
            for(const auto& value:current) {
                const auto item=value.toMap();
                const auto provider=item.value(QStringLiteral("provider")).toString();
                if(!alreadyPresent.contains(provider)) {
                    retained.push_back(value);
                    alreadyPresent.insert(provider);
                }
            }
            if(retained!=m_connections) {
                m_connections=std::move(retained);
                saveCachedConnections();
                emit stateChanged();
            }
            return;
        }
        // No active OpenProof grant: saved labels are display-only. A synthetic
        // server-confirmed subject must never authorize provider unlinking.
        m_connections=std::move(current);
        m_cachedSnapshot=!m_connections.isEmpty();
        emit stateChanged();
    });
}

void OpenProofConnectionsController::publishVerifiedConnectionsSnapshot()
{
    // A verified upstream bearer is checked server-side once more.
    // Client-authored provider claims are never trusted as link evidence.
    if(!m_verified || m_accountBearer.isEmpty()
       || !trustedHttpsEndpoint(m_cloudUrl))return;
    QUrl url=m_cloudUrl;
    url.setPath(QStringLiteral("/api/v1/cloud/connections/refresh"));
    auto request=QNetworkRequest{url};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(12000);
    request.setHeader(QNetworkRequest::ContentTypeHeader,
                      QStringLiteral("application/json"));
    request.setRawHeader("Accept","application/json");
    request.setRawHeader("Authorization","Bearer "+m_accountBearer);
    auto* reply=m_network.post(request,QByteArrayLiteral("{}"));
    const auto viewer=m_viewerFid;
    const auto generation=m_grantGeneration;
    connect(reply,&QNetworkReply::finished,this,[this,reply,viewer,generation] {
        const auto code=reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        reply->deleteLater();
        if(viewer!=m_viewerFid || generation!=m_grantGeneration)return;
        if(code==200)refreshAccountConnectionsSnapshot();
    });
}

void OpenProofConnectionsController::publishBookmarkPreviewIfMissing(
    const QString& castId,const QVariantMap& snapshot)
{
    if(!m_bookmarkPreviewsReady || m_bookmarkPreviewSent.contains(castId)
       || m_bookmarkPreviewSent.size()>=32
       || snapshot.value(QStringLiteral("text")).toString().isEmpty()
       || snapshot.value(QStringLiteral("authorFid")).toULongLong()==0)
        return;
    m_bookmarkPreviewSent.insert(castId);
    recordBookmarkMutation(castId,false,snapshot);
}

void OpenProofConnectionsController::publishPortableConnectionLabels()
{
    if(!m_viewerFid || !m_cloudSessionVerified || m_verified
       || !m_cachedSnapshot || m_portableConnectionsPublished
       || m_portableConnectionsRequest || !trustedHttpsEndpoint(m_cloudUrl))
        return;
    QJsonArray entries;
    QSet<QString> seen;
    for(const auto& value:m_connections) {
        const auto item=value.toMap();
        const auto provider=item.value(QStringLiteral("provider")).toString();
        if(!m_providers.contains(provider)||seen.contains(provider))continue;
        seen.insert(provider);
        QString url=item.value(QStringLiteral("profileUrl")).toString();
        if(!url.isEmpty()) {
            const QUrl parsed{url};
            QStringList allowedHosts;
            if(provider==QStringLiteral("x"))
                allowedHosts={QStringLiteral("x.com"),QStringLiteral("twitter.com")};
            else if(provider==QStringLiteral("github"))
                allowedHosts={QStringLiteral("github.com")};
            else if(provider==QStringLiteral("linkedin"))
                allowedHosts={QStringLiteral("linkedin.com"),
                              QStringLiteral("www.linkedin.com")};
            else if(provider==QStringLiteral("telegram"))
                allowedHosts={QStringLiteral("t.me")};
            if(parsed.scheme()!=QStringLiteral("https")
               || !allowedHosts.contains(parsed.host())
               || parsed.port()!=-1 || !parsed.userInfo().isEmpty()
               || !parsed.query().isEmpty() || !parsed.fragment().isEmpty()
               || url.size()>512)url.clear();
        }
        QString manual;
        if(provider==QStringLiteral("linkedin")) {
            manual=item.value(QStringLiteral("manualProfileUrl")).toString();
            const QUrl candidate{manual};
            if(candidate.scheme()!=QStringLiteral("https")
               || candidate.host()!=QStringLiteral("www.linkedin.com")
               || !candidate.path().startsWith(QStringLiteral("/in/"))
               || candidate.port()!=-1 || !candidate.query().isEmpty()
               || !candidate.fragment().isEmpty() || manual.size()>512)
                manual.clear();
        }
        entries.push_back(QJsonObject{
            {QStringLiteral("provider"),provider},
            {QStringLiteral("display_name"),item.value(
                QStringLiteral("displayName")).toString().left(256)},
            {QStringLiteral("preferred_username"),item.value(
                QStringLiteral("username")).toString().left(128)},
            {QStringLiteral("provider_profile_url"),url},
            {QStringLiteral("manual_profile_url"),
             manual}
        });
    }
    if(entries.isEmpty())return;
    QUrl url=m_cloudUrl;
    url.setPath(QStringLiteral("/api/v1/cloud/connections/portable"));
    auto request=QNetworkRequest{url};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(9000);
    request.setHeader(QNetworkRequest::ContentTypeHeader,
                      QStringLiteral("application/json"));
    authorizeCloudRequest(request);
    const auto body=QJsonDocument{QJsonObject{{QStringLiteral("items"),entries}}}
        .toJson(QJsonDocument::Compact);
    auto* reply=m_network.put(request,body);
    m_portableConnectionsRequest=reply;
    const auto viewer=m_viewerFid;
    const auto generation=m_grantGeneration;
    connect(reply,&QNetworkReply::finished,this,[this,reply,viewer,generation] {
        if(m_portableConnectionsRequest==reply)m_portableConnectionsRequest=nullptr;
        const auto status=reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        reply->deleteLater();
        if(viewer!=m_viewerFid || generation!=m_grantGeneration)return;
        if(status==200) {
            m_portableConnectionsPublished=true;
            refreshAccountConnectionsSnapshot();
        }
    });
}

void OpenProofConnectionsController::refreshAccountBookmarks()
{
    if(!m_viewerFid || !cloudAuthorizationReady() || !m_cloudServiceAvailable
       || m_bookmarkSnapshotRequest || !trustedHttpsEndpoint(m_cloudUrl))return;
    QUrl url=m_cloudUrl;
    url.setPath(QStringLiteral("/api/v1/cloud/bookmarks"));
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("state"),QStringLiteral("1"));
    url.setQuery(query);
    auto request=QNetworkRequest{url};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(12000);
    request.setRawHeader("Accept","application/json");
    authorizeCloudRequest(request);
    auto* reply=m_network.get(request);
    m_bookmarkSnapshotRequest=reply;
    emit cloudStateChanged();
    const auto viewer=m_viewerFid;
    const auto generation=m_grantGeneration;
    connect(reply,&QNetworkReply::finished,this,[this,reply,viewer,generation] {
        if(m_bookmarkSnapshotRequest==reply)m_bookmarkSnapshotRequest=nullptr;
        emit cloudStateChanged();
        const auto status=reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto data=reply->bytesAvailable()<=1'048'576?readOpenReply(reply):QByteArray{};
        reply->deleteLater();
        if(viewer!=m_viewerFid || generation!=m_grantGeneration || status!=200)
            return;
        const auto doc=QJsonDocument::fromJson(data);
        if(!doc.isObject() || !doc.object().value(QStringLiteral("items")).isArray())
            return;
        // Apply current canonical server state without discarding local
        // pending mutations. The normal durable outbox still owns their fate.
        QSet<QString> pending;
        for(const auto& item:m_bookmarkOutbox)
            pending.insert(item.toMap().value(QStringLiteral("cast_hash")).toString());
        QVariantList changes;
        const auto items=doc.object().value(QStringLiteral("items")).toArray();
        if(items.size()>500)return;
        m_bookmarkPreviewsReady=doc.object().value(
            QStringLiteral("preview_supported")).toBool();
        for(const auto& item:items) {
            if(!item.isObject())continue;
            auto row=item.toObject().toVariantMap();
            if(pending.contains(row.value(QStringLiteral("cast_hash")).toString()))
                continue;
            changes.push_back(std::move(row));
        }
        emit cloudBookmarkChangesReceived(changes);
        pumpBookmarkChanges();
    });
}

void OpenProofConnectionsController::restoreCachedConnections()
{
    if (!m_settings || !m_viewerFid || m_verified) return;
    const QString key = QStringLiteral("openProofConnections/lastKnown/")
        + QString::number(m_viewerFid);
    const QByteArray raw = m_settings->value(key).toString().toUtf8();
    if (raw.isEmpty() || raw.size() > 16 * 1024) return;
    const auto document = QJsonDocument::fromJson(raw);
    if (!document.isObject()) return;
    const auto snapshot = document.object();
    if (snapshot.value(QStringLiteral("fid")).toString() != QString::number(m_viewerFid)
        || !snapshot.value(QStringLiteral("connections")).isArray()) return;
    const qint64 verifiedAt = snapshot.value(QStringLiteral("verifiedAt")).toVariant().toLongLong();
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    // Saved profile metadata is informational, never authority for mutations.
    // Old or malformed records cannot masquerade as recent verification.
    if (verifiedAt <= 0 || verifiedAt > now || now - verifiedAt > 30LL * 24 * 60 * 60 * 1000) return;
    const auto entries = snapshot.value(QStringLiteral("connections")).toArray();
    if (entries.size() > 4) return;
    QVariantList restored;
    QStringList seen;
    for (const auto& item : entries) {
        if (!item.isObject()) return;
        const auto value = item.toObject();
        const QString provider = value.value(QStringLiteral("provider")).toString();
        const QString subject = value.value(QStringLiteral("subject")).toString();
        const QString name = value.value(QStringLiteral("displayName")).toString();
        const QString username = value.value(QStringLiteral("username")).toString();
        if (!QStringList{QStringLiteral("x"), QStringLiteral("github"),
                         QStringLiteral("linkedin"), QStringLiteral("telegram")}.contains(provider)
            || seen.contains(provider) || subject.isEmpty() || subject.size() > 512
            || name.size() > 256 || username.size() > 128) return;
        seen.push_back(provider);
        restored.push_back(QVariantMap{
            {QStringLiteral("provider"), provider},
            {QStringLiteral("subject"), subject},
            {QStringLiteral("displayName"), name},
            {QStringLiteral("username"), username},
            {QStringLiteral("profileUrl"), value.value(QStringLiteral("profileUrl")).toString()},
            {QStringLiteral("manualProfileUrl"), value.value(QStringLiteral("manualProfileUrl")).toString()}});
    }
    m_connections = std::move(restored);
    m_cachedSnapshot = true;
}

void OpenProofConnectionsController::saveCachedConnections() const
{
    if (!m_settings || !m_verified || !m_viewerFid) return;
    QJsonArray social;
    for (const auto& entry : m_connections) {
        const auto item = entry.toMap();
        const QString provider = item.value(QStringLiteral("provider")).toString();
        if (!QStringList{QStringLiteral("x"), QStringLiteral("github"),
                         QStringLiteral("linkedin"), QStringLiteral("telegram")}.contains(provider))
            continue;
        const QString subject = item.value(QStringLiteral("subject")).toString();
        if (subject.isEmpty() || subject.size() > 512) continue;
        social.push_back(QJsonObject{
            {QStringLiteral("provider"), provider},
            {QStringLiteral("subject"), subject},
            {QStringLiteral("displayName"), item.value(QStringLiteral("displayName")).toString().left(256)},
            {QStringLiteral("username"), item.value(QStringLiteral("username")).toString().left(128)},
            {QStringLiteral("profileUrl"), item.value(QStringLiteral("profileUrl")).toString().left(256)},
            {QStringLiteral("manualProfileUrl"), item.value(QStringLiteral("manualProfileUrl")).toString().left(256)}});
    }
    const QJsonObject snapshot{
        {QStringLiteral("fid"), QString::number(m_viewerFid)},
        {QStringLiteral("verifiedAt"), QDateTime::currentMSecsSinceEpoch()},
        {QStringLiteral("connections"), social}};
    const QString key = QStringLiteral("openProofConnections/lastKnown/")
        + QString::number(m_viewerFid);
    m_settings->setValue(key, QString::fromUtf8(QJsonDocument(snapshot).toJson(QJsonDocument::Compact)));
    m_settings->sync();
#if defined(Q_OS_WASM)
    // The persistent cache contains only public-facing profile labels, never
    // OpenProof cookies or bearer material. IDBFS persistence is serialized
    // with the existing Genycaster browser-data flush contract.
    EM_ASM({
        if (typeof Module.genycasterSyncBrowserData === 'function')
            Module.genycasterSyncBrowserData().catch(function() {});
    });
#endif
}

void OpenProofConnectionsController::clearAccountGrant()
{
    ++m_accountProofSignSerial;
    m_accountProofSigning = false;
#if defined(Q_OS_WASM)
    closeGenycasterConnectionWindow();
#endif
    ++m_grantGeneration;
    clearCastTopic();
    m_grantExpiry.stop();
    m_connectionPoll.stop();
    m_bookmarkPoll.stop();
    m_linkedInReconciled = false;
    cancelNetworkReply(m_request, this);
    cancelNetworkReply(m_bookmarkSnapshotRequest, this);
    cancelNetworkReply(m_portableConnectionsRequest, this);
    cancelNetworkReply(m_accountConnectionsRequest, this);
    cancelNetworkReply(m_cloudRequest, this);
    cancelNetworkReply(m_feedbackRead, this);
    cancelNetworkReply(m_feedbackWrite, this);
    m_feedbackStats.clear();
    m_feedbackReports.clear();
    m_feedbackError.clear();
    m_feedbackSubmitted = false;
    emit feedbackChanged();
    cancelNetworkReply(m_proEntitlementsRead, this);
    cancelNetworkReply(m_proBillingRequest, this);
    cancelNetworkReply(m_proWalletRequest, this);
    m_proWalletError.clear();
    m_proWalletVerified=false;
    emit proWalletChanged();
    m_proPaymentPoll.stop();
    m_pendingProPaymentHash.clear();
    m_pendingProPaymentQuoteId.clear();
    m_proPaymentChecks=0;
    m_proQuote.clear();
    m_proQuoteFid = 0;
    m_proBillingError.clear();
    emit proBillingChanged();
    cancelNetworkReply(m_genyAssetsRead, this);
    m_genyAssets.clear();
    m_genyAssetsFid = 0;
    m_genyAssetsFetchedAt = 0;
    emit genyAssetsChanged();
    m_proEntitlements.clear();
    m_proEntitlementsFid = 0;
    m_proEntitlementsFetchedAt = 0;
    m_proEntitlementsRetryAfter = 0;
    emit proEntitlementsChanged();
    cancelNetworkReply(m_draftRequest, this);
    m_draftRemoteInitialized=false;
    m_draftConflict=false;
    // Losing the short-lived OpenProof grant does not invalidate a verified
    // Genycaster browser session or its last known profile CAS revision.
    // Account switches clear m_cloudSessionVerified before reaching here.
    if(!m_cloudSessionVerified) {
        m_cloudRevision=0;
        m_cloudProfileExtras.clear();
    }
    m_cloudError.clear();
    emit cloudStateChanged();
    m_accountBearer.fill('\0');
    m_accountBearer.clear();
    m_accountSubject.clear();
    m_connections.clear();
    m_verified = false;
    m_cachedSnapshot = false;
    m_actionBusy = false;
    m_pendingProvider.clear();
    m_reconnectingLinkedIn = false;
    m_remainingPolls = 0;
}

QString OpenProofConnectionsController::topicOutboxKey() const
{
    return m_viewerFid
        ? QStringLiteral("topics/account_%1/outbox").arg(m_viewerFid) : QString{};
}

void OpenProofConnectionsController::fetchTopics()
{
    // Resume the user's last read-only filter after a verified account grant
    // is restored. No signer provisioning, protocol write or login popup.
    if (cloudAuthorizationReady() && !m_activeCastTopic.isEmpty()
        && !m_topicCastsRequest && m_topicCastItems.isEmpty())
        fetchTopicCastPage();
    // Topic metadata belongs to authenticated GenyCaster accounts. Never
    // probe the protected endpoint without a verified bearer or browser session.
    if(m_topicCatalogRequest || !cloudAuthorizationReady()
       || !trustedHttpsEndpoint(m_cloudUrl)) return;
    QUrl endpoint=m_cloudUrl;
    endpoint.setPath(QStringLiteral("/api/v1/cloud/topics"));
    endpoint.setQuery(QString{});
    QNetworkRequest request{endpoint};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(9'000);
    request.setRawHeader("Accept","application/json");
    authorizeCloudRequest(request);
    auto* reply=m_network.get(request);
    m_topicCatalogRequest=reply;
    const auto generation=m_grantGeneration;
    emit topicsChanged();
    connect(reply,&QNetworkReply::finished,this,[this,reply,generation] {
        if(m_topicCatalogRequest==reply)m_topicCatalogRequest=nullptr;
        const int code=reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if(generation==m_grantGeneration && code==200
                && reply->error()==QNetworkReply::NoError) {
            QJsonParseError error;
            const auto document=QJsonDocument::fromJson(readOpenReply(reply),&error);
            const auto items=document.object().value(QStringLiteral("items")).toArray();
            QVariantList cleaned;
            QSet<QString> seen;
            static const QRegularExpression slugPattern{
                QStringLiteral("^[a-z][a-z0-9-]{1,63}$")};
            for(const auto& value : items) {
                const auto item=value.toObject();
                const auto slug=item.value(QStringLiteral("slug")).toString();
                if(!slugPattern.match(slug).hasMatch() || seen.contains(slug))continue;
                seen.insert(slug);
                cleaned.push_back(QVariantMap{
                    {QStringLiteral("slug"),slug},
                    {QStringLiteral("cast_count"),
                        item.value(QStringLiteral("cast_count")).toInt()}
                });
            }
            if(error.error==QJsonParseError::NoError && !cleaned.isEmpty()) {
                m_topicCatalog=std::move(cleaned);
                m_topicsError.clear();
            } else {
                m_topicsError=QStringLiteral("Invalid topic catalog response");
            }
        } else if(generation==m_grantGeneration)
            m_topicsError=QStringLiteral("Topics could not be refreshed");
        reply->deleteLater();
        emit topicsChanged();
    });
}

void OpenProofConnectionsController::clearCastTopic()
{
    ++m_topicCastsGeneration;
    cancelNetworkReply(m_topicCastsRequest, this);
    m_activeCastTopic.clear();
    m_topicAuthorFid.clear();
    m_topicCastItems.clear();
    m_topicCastOffset=0;
    m_topicCastsHasMore=false;
    m_topicCastsError.clear();
    emit topicCastsChanged();
}

void OpenProofConnectionsController::selectCastTopic(
    const QString& slug, const QString& authorFid)
{
    static const QRegularExpression slugPattern{
        QStringLiteral("^[a-z][a-z0-9-]{1,63}$")};
    static const QRegularExpression fidPattern{
        QStringLiteral("^[1-9][0-9]{0,18}$")};
    clearCastTopic();
    if(!slugPattern.match(slug).hasMatch()
       || (!authorFid.isEmpty() && !fidPattern.match(authorFid).hasMatch()))
        return;
    m_activeCastTopic=slug;
    m_topicAuthorFid=authorFid;
    if (!cloudAuthorizationReady()) {
        // Keep the selected topic and show pending state. fetchTopics()
        // will resume this read when the existing account grant returns.
        // Do not ask the user to re-sign a protocol message.
        emit topicCastsChanged();
        return;
    }
    fetchTopicCastPage();
}

void OpenProofConnectionsController::loadMoreTopicCasts()
{
    if(m_topicCastsHasMore && !m_topicCastsRequest)fetchTopicCastPage();
}

void OpenProofConnectionsController::fetchTopicCastPage()
{
    if(m_activeCastTopic.isEmpty() || m_topicCastsRequest
       || !cloudAuthorizationReady() || !trustedHttpsEndpoint(m_cloudUrl))
        return;
    constexpr int pageSize=30;
    const auto offset=m_topicCastOffset;
    QUrl endpoint=m_cloudUrl;
    endpoint.setPath(QStringLiteral("/api/v1/cloud/topic_casts"));
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("topic"),m_activeCastTopic);
    query.addQueryItem(QStringLiteral("limit"),QString::number(pageSize));
    query.addQueryItem(QStringLiteral("offset"),QString::number(offset));
    if(!m_topicAuthorFid.isEmpty())
        query.addQueryItem(QStringLiteral("author_fid"),m_topicAuthorFid);
    endpoint.setQuery(query);
    QNetworkRequest request{endpoint};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(12'000);
    request.setRawHeader("Accept","application/json");
    authorizeCloudRequest(request);
    auto* reply=m_network.get(request);
    m_topicCastsRequest=reply;
    const auto requestGeneration=m_topicCastsGeneration;
    const auto viewer=m_viewerFid;
    const auto currentTopic=m_activeCastTopic;
    m_topicCastsError.clear();
    emit topicCastsChanged();
    connect(reply,&QNetworkReply::finished,this,
            [this,reply,requestGeneration,viewer,currentTopic,offset] {
        if(m_topicCastsRequest==reply)m_topicCastsRequest=nullptr;
        const auto status=reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if(requestGeneration!=m_topicCastsGeneration
           || viewer!=m_viewerFid || currentTopic!=m_activeCastTopic) {
            reply->deleteLater();
            return;
        }
        const auto body=readOpenReply(reply);
        if(status!=200 || reply->error()!=QNetworkReply::NoError
           || body.size()>64*1024) {
            m_topicCastsError=status==401
                ? QStringLiteral("Sign in to browse GenyCaster topics")
                : QStringLiteral("Unable to load topic casts");
        } else {
            QJsonParseError parseError;
            const auto doc=QJsonDocument::fromJson(body,&parseError);
            const auto rows=doc.object().value(QStringLiteral("items")).toArray();
            static const QRegularExpression hashPattern{
                QStringLiteral("^0x[0-9a-fA-F]{40}$")};
            QSet<QString> known;
            for(const auto& existing : m_topicCastItems)
                known.insert(existing.toMap().value(QStringLiteral("cast_hash")).toString());
            if(parseError.error!=QJsonParseError::NoError || rows.size()>30) {
                m_topicCastsError=QStringLiteral("Invalid topic response");
            } else {
                for(const auto& row : rows) {
                    const auto obj=row.toObject();
                    const auto hash=obj.value(QStringLiteral("cast_hash")).toString().toLower();
                    if(!hashPattern.match(hash).hasMatch() || known.contains(hash))
                        continue;
                    known.insert(hash);
                    m_topicCastItems.push_back(QVariantMap{
                        {QStringLiteral("cast_hash"),hash},
                        {QStringLiteral("author_fid"),
                         obj.value(QStringLiteral("author_fid")).toString()}});
                }
                // The server offset counts raw rows. Invalid or duplicate hashes
                // must not cause the next page to repeat this same window.
                m_topicCastOffset=offset+rows.size();
                m_topicCastsHasMore=rows.size()==pageSize;
            }
        }
        reply->deleteLater();
        emit topicCastsChanged();
    });
}

void OpenProofConnectionsController::saveCastTopics(
    const QString& castHash,const QStringList& slugs)
{
    if(!m_viewerFid || slugs.isEmpty() || slugs.size()>3)return;
    static const QRegularExpression castPattern{
        QStringLiteral("^0x[0-9a-fA-F]{40}$")};
    static const QRegularExpression topicPattern{
        QStringLiteral("^[a-z][a-z0-9-]{1,63}$")};
    if(!castPattern.match(castHash).hasMatch())return;
    QSet<QString> unique;
    for(const auto& slug : slugs) {
        if(!topicPattern.match(slug).hasMatch() || unique.contains(slug))return;
        unique.insert(slug);
    }
    if(!m_settings)return;
    const auto normalized=castHash.toLower();
    QVariantList remaining;
    for(const auto& item : m_topicOutbox) {
        if(item.toMap().value(QStringLiteral("cast_hash")).toString()!=normalized)
            remaining.push_back(item);
    }
    remaining.push_back(QVariantMap{
        {QStringLiteral("cast_hash"),normalized},
        {QStringLiteral("topics"),slugs},
        {QStringLiteral("fid"),QVariant::fromValue<qulonglong>(m_viewerFid)}
    });
    m_topicOutbox=std::move(remaining);
    m_settings->setValue(topicOutboxKey(),m_topicOutbox);
    m_settings->sync();
    pumpTopicWrites();
}

void OpenProofConnectionsController::pumpTopicWrites()
{
    if(m_topicSaveRequest || m_topicOutbox.isEmpty() || !m_viewerFid
        || !cloudAuthorizationReady() || !trustedHttpsEndpoint(m_cloudUrl))return;
    const auto item=m_topicOutbox.first().toMap();
    if(item.value(QStringLiteral("fid")).toULongLong()!=m_viewerFid)return;
    QUrl endpoint=m_cloudUrl;
    endpoint.setPath(QStringLiteral("/api/v1/cloud/cast_topics"));
    endpoint.setQuery(QString{});
    QNetworkRequest request{endpoint};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(9'000);
    request.setHeader(QNetworkRequest::ContentTypeHeader,
                      QStringLiteral("application/json"));
    request.setRawHeader("Accept","application/json");
    authorizeCloudRequest(request);
    const auto payload=QJsonObject{
        {QStringLiteral("cast_hash"),item.value(QStringLiteral("cast_hash")).toString()},
        {QStringLiteral("topics"),QJsonArray::fromStringList(
            item.value(QStringLiteral("topics")).toStringList())}
    };
    auto* reply=m_network.put(request,QJsonDocument(payload).toJson(QJsonDocument::Compact));
    m_topicSaveRequest=reply;
    const auto generation=m_grantGeneration;
    const auto owner=m_viewerFid;
    connect(reply,&QNetworkReply::finished,this,[this,reply,generation,owner,item] {
        if(m_topicSaveRequest==reply)m_topicSaveRequest=nullptr;
        const auto code=reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if(generation==m_grantGeneration && owner==m_viewerFid) {
            if(code==200 || code==400 || code==409) {
                for(auto it=m_topicOutbox.begin();it!=m_topicOutbox.end();++it) {
                    if(it->toMap()==item) {m_topicOutbox.erase(it);break;}
                }
                if(m_settings) {
                    m_settings->setValue(topicOutboxKey(),m_topicOutbox);
                    m_settings->sync();
                }
            }
            m_topicsError=code==200 ? QString{} :
                QStringLiteral("Unable to save cast topics");
            emit topicsChanged();
        }
        reply->deleteLater();
        if(generation!=m_grantGeneration || owner!=m_viewerFid)return;
        if(code==200 || code==400 || code==409) {
            // A resolved item must not strand the remaining offline queue.
            m_topicRetryDelayMs=10'000;
            if(code==200) {
                // The user may already be viewing the selected topic while
                // this newly published cast finishes indexing. Refresh that
                // server-backed filter immediately after its write commits.
                const auto slugs=item.value(QStringLiteral("topics")).toStringList();
                const auto topic=m_activeCastTopic;
                const auto author=m_topicAuthorFid;
                if(slugs.contains(topic) &&
                   (author.isEmpty() || author==QString::number(owner)))
                    selectCastTopic(topic,author);
                fetchTopics(); // Refresh counts after an accepted association.
            }
            pumpTopicWrites();
        } else if(!m_topicOutbox.isEmpty()) {
            // The protocol's indexing may lag behind a confirmed post.
            // Keep the durable association and retry without user action.
            const int delay=m_topicRetryDelayMs;
            m_topicRetryDelayMs=std::min(m_topicRetryDelayMs*2,120'000);
            QTimer::singleShot(delay,this,[this,owner,generation] {
                if(owner==m_viewerFid && generation==m_grantGeneration)
                    pumpTopicWrites();
            });
        }
    });
}

void OpenProofConnectionsController::sendBookmarkCollectionRequest(
    const QString& resource, const QVariantMap& body, const bool upload,
    const QString& queryId)
{
    if (m_bookmarkCollectionRequest || !m_viewerFid
        || !cloudAuthorizationReady() || !trustedHttpsEndpoint(m_cloudUrl)) return;
    if (resource != QStringLiteral("bookmark_collections")
        && resource != QStringLiteral("bookmark_collection_items")) return;
    QUrl endpoint=m_cloudUrl;
    endpoint.setPath(QStringLiteral("/api/v1/cloud/") + resource);
    endpoint.setQuery(QString{});
    if(!queryId.isEmpty()) {
        QUrlQuery query;
        query.addQueryItem(QStringLiteral("collection_id"),queryId);
        endpoint.setQuery(query);
    }
    QNetworkRequest request{endpoint};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(9'000);
    request.setRawHeader("Accept","application/json");
    authorizeCloudRequest(request);
    QNetworkReply* reply{};
    if(upload) {
        request.setHeader(QNetworkRequest::ContentTypeHeader,QStringLiteral("application/json"));
        reply=m_network.put(request,QJsonDocument(QJsonObject::fromVariantMap(body))
                                .toJson(QJsonDocument::Compact));
    } else reply=m_network.get(request);
    m_bookmarkCollectionRequest=reply;
    m_bookmarkCollectionsError.clear();
    emit bookmarkCollectionsChanged();
    const auto generation=m_grantGeneration;
    const auto viewer=m_viewerFid;
    connect(reply,&QNetworkReply::finished,this,
            [this,reply,generation,viewer,resource,upload,queryId] {
        if(m_bookmarkCollectionRequest==reply) m_bookmarkCollectionRequest=nullptr;
        const int status=reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QByteArray bytes=reply->bytesAvailable()<=96*1024
            ? readOpenReply(reply) : QByteArray{};
        reply->deleteLater();
        if(generation!=m_grantGeneration || viewer!=m_viewerFid)return;
        const QJsonDocument document=QJsonDocument::fromJson(bytes);
        if(status!=200 || !document.isObject()) {
            m_bookmarkCollectionsError=QStringLiteral("Could not update bookmark collections");
            emit bookmarkCollectionsChanged();
            return;
        }
        if(!upload) {
            const QJsonValue values=document.object().value(QStringLiteral("items"));
            if(!values.isArray() || values.toArray().size()>500) {
                m_bookmarkCollectionsError=QStringLiteral("Invalid collection response");
                emit bookmarkCollectionsChanged();
                return;
            }
            QVariantList items;
            for(const auto& value : values.toArray())
                if(value.isObject())items.push_back(value.toObject().toVariantMap());
            if(resource==QStringLiteral("bookmark_collections")) {
                m_bookmarkCollections=std::move(items);
            } else if(queryId.isEmpty()) {
                m_bookmarkMembershipItems=std::move(items);
            } else if(queryId==m_activeBookmarkCollection) {
                m_bookmarkCollectionItems=std::move(items);
            }
        }
        m_bookmarkCollectionsError.clear();
        emit bookmarkCollectionsChanged();
        if(upload) {
            // Reads are ordered after the committed write. Avoid optimistic
            // membership state or caching account-wide lists across FIDs.
            QMetaObject::invokeMethod(this,[this] { refreshBookmarkCollections(); },
                                      Qt::QueuedConnection);
        } else if(resource==QStringLiteral("bookmark_collections")) {
            const auto selected=m_activeBookmarkCollection;
            QMetaObject::invokeMethod(this,[this,selected] {
                if(selected!=m_activeBookmarkCollection)return;
                if(selected.isEmpty()) {
                    sendBookmarkCollectionRequest(
                        QStringLiteral("bookmark_collection_items"),{},false);
                } else {
                    selectBookmarkCollection(selected);
                }
            },Qt::QueuedConnection);
        } else if(resource==QStringLiteral("bookmark_collection_items")
                  && !queryId.isEmpty()) {
            QMetaObject::invokeMethod(this,[this] {
                sendBookmarkCollectionRequest(
                    QStringLiteral("bookmark_collection_items"),{},false);
            },Qt::QueuedConnection);
        }
    });
}

void OpenProofConnectionsController::requestBookmarkCollectionChoice(
    const QString& castHash)
{
    static const QRegularExpression pattern{
        QStringLiteral("^0x[0-9a-fA-F]{40}$")};
    if(!m_viewerFid || !cloudAuthorizationReady()
       || !pattern.match(castHash).hasMatch())return;
    emit bookmarkCollectionChoiceRequested(castHash.toLower());
}

void OpenProofConnectionsController::refreshBookmarkCollections()
{
    sendBookmarkCollectionRequest(QStringLiteral("bookmark_collections"),{},false);
}

void OpenProofConnectionsController::selectBookmarkCollection(const QString& id)
{
    static const QRegularExpression uuid{
        QStringLiteral("^[0-9a-fA-F]{8}-(?:[0-9a-fA-F]{4}-){3}[0-9a-fA-F]{12}$")};
    if(!id.isEmpty() && !uuid.match(id).hasMatch())return;
    if(m_bookmarkCollectionRequest)return;
    m_activeBookmarkCollection=id.toLower();
    m_bookmarkCollectionItems.clear();
    emit bookmarkCollectionsChanged();
    if(!id.isEmpty())
        sendBookmarkCollectionRequest(QStringLiteral("bookmark_collection_items"),
                                      {},false,m_activeBookmarkCollection);
}

void OpenProofConnectionsController::createBookmarkCollection(const QString& name)
{
    if(name.trimmed()!=name || name.isEmpty() || name.size()>80)return;
    sendBookmarkCollectionRequest(QStringLiteral("bookmark_collections"),
        {{QStringLiteral("action"),QStringLiteral("create")},
         {QStringLiteral("id"),QUuid::createUuid().toString(QUuid::WithoutBraces)},
         {QStringLiteral("name"),name}},true);
}

void OpenProofConnectionsController::renameBookmarkCollection(
    const QString& id,const QString& name,const QString& revision)
{
    if(name.trimmed()!=name || name.isEmpty() || name.size()>80)return;
    sendBookmarkCollectionRequest(QStringLiteral("bookmark_collections"),
        {{QStringLiteral("action"),QStringLiteral("rename")},
         {QStringLiteral("id"),id},{QStringLiteral("name"),name},
         {QStringLiteral("expected_revision"),revision}},true);
}

void OpenProofConnectionsController::deleteBookmarkCollection(
    const QString& id,const QString& revision)
{
    if(id==m_activeBookmarkCollection) {
        m_activeBookmarkCollection.clear();
        m_bookmarkCollectionItems.clear();
        emit bookmarkCollectionsChanged();
    }
    sendBookmarkCollectionRequest(QStringLiteral("bookmark_collections"),
        {{QStringLiteral("action"),QStringLiteral("delete")},
         {QStringLiteral("id"),id},{QStringLiteral("expected_revision"),revision}},true);
}

void OpenProofConnectionsController::setBookmarkCollectionMembership(
    const QString& castHash,const QString& collectionId,const bool remove)
{
    static const QRegularExpression hash{QStringLiteral("^0x[0-9a-fA-F]{40}$")};
    if(!hash.match(castHash).hasMatch())return;
    sendBookmarkCollectionRequest(QStringLiteral("bookmark_collection_items"),
        {{QStringLiteral("collection_id"),collectionId},
         {QStringLiteral("cast_hash"),castHash.toLower()},
         {QStringLiteral("remove"),remove}},true);
}

void OpenProofConnectionsController::retryNativeEnrollment()
{
    if (m_viewerFid == 0 || m_nativeEnrollmentPhase == QStringLiteral("pending"))
        return;
    emit nativeEnrollmentRetryRequested();
}

void OpenProofConnectionsController::setNativeEnrollmentPhase(
    const qulonglong fid, QString phase)
{
    if (fid == 0 || m_viewerFid != fid
        || (phase != QStringLiteral("pending")
            && phase != QStringLiteral("linked")
            && phase != QStringLiteral("wallet-linked")
            && phase != QStringLiteral("retry"))) {
        return;
    }
    if (m_nativeEnrollmentPhase == phase) return;
    m_nativeEnrollmentPhase = std::move(phase);
    emit stateChanged();
}

void OpenProofConnectionsController::setViewerNetwork(const QString& network)
{
    if(network != QStringLiteral("farcaster")
       && network != QStringLiteral("hypersnap")
       && !network.isEmpty())return;
    if(m_viewerNetwork==network)return;
    m_viewerNetwork = network;
    // A protocol switch must not expose a previous account's private status.
    cancelNetworkReply(m_profileStatusRead,this);
    cancelNetworkReply(m_profileStatusWrite,this);
    m_profileStatus.clear();
    m_profileStatusFid=0;
    m_profileStatusNetwork.clear();
    m_profileStatusRevision=0;
    m_profileStatusError.clear();
    emit profileStatusChanged();
    cancelNetworkReply(m_publicProfileExtrasRead,this);
    m_publicProfileExtras.clear();
    m_publicProfileExtrasFid.clear();
    m_publicProfileExtrasNetwork.clear();
    emit publicProfileExtrasChanged();
}

void OpenProofConnectionsController::setViewerFid(const qulonglong fid)
{
    setViewerPrincipal(fid,fid?m_viewerNetwork:QString{});
}

void OpenProofConnectionsController::setViewerPrincipal(const qulonglong fid,const QString& network)
{
    if (m_viewerFid == fid && m_viewerNetwork==network) return;
    if(fid && network!=QStringLiteral("farcaster") && network!=QStringLiteral("hypersnap"))return;
    clearPushPreferences();
    if(m_viewerFid) {
#if !defined(Q_OS_WASM)
        // Write intent before cancelling requests and switching the viewer.
        if(!genycaster::identity::cloud_retirement::mark(m_viewerNetwork,m_viewerFid))
            qWarning()<<"Cloud device retirement storage unavailable";
        flushCloudRevocations();
#endif
        revokeAccountSession();
    }
    setViewerNetwork(network);
    cancelAccountSessionRequest();
    m_cloudSessionVerified=false;
    m_cloudDeviceVerified=false;
    m_cloudDeviceAttempted=false;
    m_cloudCsrf.clear();
    m_accountProofAttempted=false;
    m_accountProofAccessDenied=false;
    m_proSessionRepairAttempted=false;
    m_accountProofError.clear();
    m_authorization.cancel();
    clearAccountGrant();
    m_authorizing = false;
    m_approvalUrl.clear();
    m_error.clear();
    m_viewerFid = fid;
    emit pushPreferencesChanged();
    // Do not retain owner-only mood or stale public projections on sign-out,
    // account replacement, or another FID becoming the active viewer.
    cancelNetworkReply(m_profileStatusRead,this);
    cancelNetworkReply(m_profileStatusWrite,this);
    m_profileStatus.clear();
    m_profileStatusFid=0;
    m_profileStatusNetwork.clear();
    m_profileStatusRevision=0;
    m_profileStatusError.clear();
    emit profileStatusChanged();
    cancelNetworkReply(m_publicProfileExtrasRead,this);
    m_publicProfileExtras.clear();
    m_publicProfileExtrasFid.clear();
    m_publicProfileExtrasNetwork.clear();
    emit publicProfileExtrasChanged();
    m_nativeEnrollmentPhase = QStringLiteral("idle");
    cancelNetworkReply(m_streakRead, this);
    cancelNetworkReply(m_streakWrite, this);
    m_pendingStreakCasts=m_settings && fid
        ? m_settings->value(QStringLiteral("streak/outbox/%1").arg(fid)).toStringList()
        : QStringList{};
    m_streakRetryDelayMs=10'000;
    m_streakFetchedAtMs=0;
    cancelNetworkReply(m_publicActivityRead, this);
    m_publicActivityFid=0;
    m_publicActivitySource=QStringLiteral("casts");
    m_publicActivityGithubLogin.clear();
    cancelNetworkReply(m_streakPreferencesRead, this);
    cancelNetworkReply(m_streakPreferencesWrite, this);
    cancelNetworkReply(m_stickerPacksRead, this);
    cancelNetworkReply(m_stickerPacksWrite, this);
    m_stickerPackIds.clear();
    m_stickerPacksRevision=0;
    m_stickerPacksFetchedAt=0;
    m_stickerPacksLoaded=false;
    m_stickerPacksError.clear();
    emit stickerPacksChanged();
    cancelNetworkReply(m_mutedProfilesRead, this);
    cancelNetworkReply(m_mutedProfilesWrite, this);
    cancelNetworkReply(m_buzzPreferenceRead, this);
    cancelNetworkReply(m_buzzPreferenceWrite, this);
    cancelNetworkReply(m_buzzSend, this);
    cancelNetworkReply(m_buzzInboxRead, this);
    cancelNetworkReply(m_buzzAck, this);
    m_buzzPreferences.clear();
    m_buzzInbox.clear();
    m_buzzError.clear();
    m_buzzPreferencesReady=false;
    m_buzzPreferencesFetchedAt=0;
    m_buzzLastSentFid=0;
    emit genyBuzzChanged();
    m_mutedProfileFids.clear();
    m_mutedProfilesRevision=0;
    m_mutedProfilesFetchedAt=0;
    m_mutedProfilesLoaded=false;
    m_mutedProfilesError.clear();
    emit mutedProfilesChanged();
    cancelNetworkReply(m_streakLeaderboardRead, this);
    m_streakPreferences.clear();
    m_streakLeaderboard.clear();
    m_streak = m_settings && fid
        ? m_settings->value(QStringLiteral("streak/snapshot/%1").arg(fid)).toMap()
        : QVariantMap{};
    // Current run is tied to the UTC calendar day. Never display a cached
    // current value as today's count if the snapshot was saved yesterday.
    if (m_streak.value(QStringLiteral("as_of_utc_day")).toString()
        != QDateTime::currentDateTimeUtc().date().toString(Qt::ISODate))
        m_streak.clear();
    m_streakError.clear();
    emit streakChanged();
    cancelNetworkReply(m_bookmarkCollectionRequest, this);
    m_bookmarkCollections.clear();
    m_bookmarkCollectionItems.clear();
    m_bookmarkMembershipItems.clear();
    m_activeBookmarkCollection.clear();
    m_bookmarkCollectionsError.clear();
    emit bookmarkCollectionsChanged();
    cancelNetworkReply(m_topicCatalogRequest, this);
    m_topicCatalog = offlineTopicCatalog();
    cancelNetworkReply(m_topicSaveRequest, this);
    m_topicOutbox=topicOutboxKey().isEmpty() || !m_settings
        ? QVariantList{} : m_settings->value(topicOutboxKey()).toList();
    m_topicRetryDelayMs=10'000;
    m_topicsError.clear();
    emit topicsChanged();
    const QString key=bookmarkStorageKey();
    m_bookmarkOutbox=key.isEmpty() || !m_settings
        ? QVariantList{} : m_settings->value(key+QStringLiteral("/outbox")).toList();
    m_bookmarkError.clear();
    emit cloudStateChanged();
    m_bookmarkCursor=key.isEmpty() || !m_settings
        ? QStringLiteral("0") : m_settings->value(
            key+QStringLiteral("/cursor"),QStringLiteral("0")).toString();
    m_legacyBookmarksPending=false;
    m_legacyBookmarkCandidates.clear();
    m_bookmarkHistoryKeys.clear();
    m_bookmarkPreviewsReady=false;
    m_bookmarkPreviewSent.clear();
    m_portableConnectionsPublished=false;
    m_notificationSeenAtMs=m_settings && fid
        ? m_settings->value(QStringLiteral("notifications/v2/seen_at/%1/%2").arg(m_viewerNetwork).arg(fid),
                            0).toLongLong() : 0;
    m_notificationRemoteAtMs=0;
    const auto draftKey=draftStorageKey();
    m_draftRevision=draftKey.isEmpty() || !m_settings ? 0 :
        m_settings->value(draftKey+QStringLiteral("/revision"),0).toInt();
    m_draftMutationSerial=draftKey.isEmpty() || !m_settings ? 0 :
        m_settings->value(draftKey+QStringLiteral("/serial"),0).toULongLong();
    m_draftRemoteRevision=0;
    m_draftRemoteInitialized=false;
    m_draftConflict=false;
    restoreCachedConnections();
    emit stateChanged();
    if(m_viewerFid)restoreAccountSession();
}

void OpenProofConnectionsController::acceptAuthenticatedGrant(
    QByteArray bearer, QString subject, const std::uint64_t fid,
    const int expiresSeconds)
{
    if (!m_viewerFid || fid != m_viewerFid || bearer.isEmpty()
        || bearer.size() > 8192 || subject.isEmpty() || subject.size() > 512
        || !trustedHttpsEndpoint(m_gatewayUrl)) {
        bearer.fill('\0');
        return;
    }
    // A delegated grant may be delivered immediately before its own
    // Authenticated observer. Do not invalidate that observer's generation
    // unless a previous authenticated grant really needs replacement.
    if (!m_accountBearer.isEmpty()) clearAccountGrant();
    m_cloudDeviceAttempted=false;
    m_accountProofAccessDenied=false;
    m_accountBearer = std::move(bearer);
    m_accountSubject = std::move(subject);
    m_grantExpiry.start(std::clamp(expiresSeconds - 10, 1, 3'590) * 1'000);
    m_error.clear();
    fetchTopics();
    refreshConnections();
    pumpStreakWrites();
}

void OpenProofConnectionsController::acceptRecoveryGrant(
    QByteArray ticket, QString subject, const std::uint64_t fid,
    const int expiresSeconds)
{
    // The one-time proof established OpenProof identity on the server; only
    // the time-limited account capability enters this process, never cookies
    // or a secret custody key. A stale/out-of-order FID must be rejected.
    static const QRegularExpression ticketFormat{
        QStringLiteral("^recovery\\.[A-Za-z0-9_-]{43}$")};
    if (!m_viewerFid || fid != m_viewerFid ||
        subject.isEmpty() || subject.size() > 512 ||
        !ticketFormat.match(QString::fromLatin1(ticket)).hasMatch() ||
        expiresSeconds < 60 || expiresSeconds > 3600 ||
        !trustedHttpsEndpoint(m_gatewayUrl)) {
        ticket.fill('\0');
        return;
    }
    if (!m_accountBearer.isEmpty()) clearAccountGrant();
    m_cloudDeviceAttempted=false;
    m_accountProofAccessDenied=false;
    m_accountBearer = std::move(ticket);
    m_accountSubject = std::move(subject);
    m_grantExpiry.start(std::clamp(expiresSeconds - 10, 1, 3'590) * 1'000);
    m_error.clear();
    // The account server independently verifies the short-lived recovery
    // bearer. Native devices need their own persistent authenticated session.
    emit stateChanged();
    m_bookmarkPoll.start();
    bootstrapAccountSession();
    if (!m_cloudServiceAvailable) checkCloudService();
    fetchTopics();
    refreshConnections();
    pumpTopicWrites();
    pumpStreakWrites();
}

void OpenProofConnectionsController::stopAuthorization()
{
    if (!m_authorizing) return;
    m_authorization.cancel();
    m_authorizing = false;
    m_approvalUrl.clear();
    emit stateChanged();
}

void OpenProofConnectionsController::authorizeAccount()
{
    if (!m_viewerFid || m_authorizing) return;
    clearAccountGrant();
    m_authorizing = true;
    m_approvalUrl.clear();
    m_error.clear();
    const auto requiredFid = m_viewerFid;
    const auto generation = m_grantGeneration;
    emit stateChanged();
    // Connections authorization comes from a signed Farcaster proof, not
    // from Genyleap credentials or OpenProof's device-login screen. The same
    // proof is checked against the currently displayed FID on both sides.
    m_authorization.beginFarcaster(
        [this, generation](BrowserOpenProofState state) {
            if (generation != m_grantGeneration) return;
            switch (state.phase) {
            case BrowserOpenProofState::Phase::AwaitingApproval:
                m_approvalUrl = state.approvalUrl; break;
            case BrowserOpenProofState::Phase::Failed:
                m_error = state.error;
                m_authorizing = false;
                m_approvalUrl.clear(); break;
            case BrowserOpenProofState::Phase::Authenticated:
            case BrowserOpenProofState::Phase::SignedOut:
                m_authorizing = false;
                m_approvalUrl.clear(); break;
            case BrowserOpenProofState::Phase::Starting:
                break;
            }
            emit stateChanged();
        },
        [this, requiredFid, generation](QByteArray ticket, QString subject,
                                         const std::uint64_t fid, const int expirySeconds) {
            if (generation != m_grantGeneration || !requiredFid
                || m_viewerFid != requiredFid || fid != requiredFid) {
                ticket.fill('\0');
                m_error = QStringLiteral("Farcaster proof must match your active profile.");
                m_authorizing = false;
                emit stateChanged();
                return;
            }
            acceptRecoveryGrant(std::move(ticket), std::move(subject), fid,
                                expirySeconds);
        });
}

QUrl OpenProofConnectionsController::gatewayActionUrl(const QString& suffix) const
{
    if (!trustedHttpsEndpoint(m_gatewayUrl)) return {};
    QUrl url = m_gatewayUrl;
    url.setPath(m_gatewayUrl.path() + suffix);
    return url;
}

void OpenProofConnectionsController::sendAccountRequest(
    const QUrl& url, QByteArray body, std::function<void(int, QByteArray)> callback)
{
    if (!m_viewerFid || m_accountBearer.isEmpty() || m_request
        || !trustedHttpsEndpoint(url) || url.scheme() != m_gatewayUrl.scheme() || url.host() != m_gatewayUrl.host() || url.port() != m_gatewayUrl.port()) {
        return;
    }
    auto request = QNetworkRequest{url};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(10'000);
    request.setRawHeader("Accept", "application/json");
    request.setRawHeader("Authorization", "Bearer " + m_accountBearer);
    QNetworkReply* reply{};
    if (body.isNull()) {
        reply = m_network.get(request);
    } else {
        request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
        reply = m_network.post(request, body);
    }
    m_request = reply;
    const auto generation = m_grantGeneration;
    connect(reply, &QNetworkReply::finished, this,
        [this, generation, reply, callback = std::move(callback)] {
            if (m_request == reply) m_request = nullptr;
            const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            const bool valid = reply->error() == QNetworkReply::NoError
                || (status >= 400 && status < 500);
            const QByteArray data = valid && reply->bytesAvailable() <= 64 * 1024
                ? readOpenReply(reply) : QByteArray{};
            reply->deleteLater();
            if (generation != m_grantGeneration) return;
            if (status == 401 || status == 403) {
                clearAccountGrant();
                restoreCachedConnections();
                m_error.clear();
                emit stateChanged();
                return;
            }
            callback(valid ? status : 0, data);
        });
}

void OpenProofConnectionsController::refreshConnections()
{
    if (m_accountBearer.isEmpty() || m_request) return;
    sendAccountRequest(gatewayActionUrl(), {},
        [this](const int status, QByteArray payload) {
            const auto parsed = QJsonDocument::fromJson(payload);
            if (status != 200 || !parsed.isObject()
                || !parsed.object().value(QStringLiteral("connections")).isArray()) {
                if (m_pendingProvider.isEmpty())
                    m_error = QStringLiteral("Unable to read OpenProof connections.");
                emit stateChanged();
                return;
            }
            const auto values = parsed.object().value(QStringLiteral("connections")).toArray();
            bool linkedFid = false;
            int farcasterClaims = 0;
            QVariantList current{};
            for (const auto& value : values) {
                if (!value.isObject()) continue;
                const auto json = value.toObject();
                const QString provider = json.value(QStringLiteral("provider")).toString();
                const QString subject = json.value(QStringLiteral("subject")).toString();
                if (!validProviderName(provider) || subject.size() > 512) continue;
                if (provider == QStringLiteral("farcaster")) {
                    ++farcasterClaims;
                    bool valid{};
                    const auto fidValue = json.value(QStringLiteral("fid"));
                    const qulonglong linked = fidValue.toVariant().toULongLong(&valid);
                    linkedFid = linkedFid || (valid && linked == m_viewerFid);
                }
                // Never synthesize a LinkedIn vanity URL from display_name or
                // the OIDC sub. Prefer provider-backed profile_url and only
                // use preferred_username when that exact claim is available.
                QString publicUrl;
                QString handle = json.value(QStringLiteral("preferred_username")).toString();
                if (provider == QStringLiteral("github")) {
                    // GitHub may return a provider-backed profile URL without
                    // preferred_username. Never infer the login from an
                    // editable bio or the opaque OpenProof subject.
                    const QUrl candidate{json.value(QStringLiteral("profile_url")).toString()};
                    static const QRegularExpression githubPath{
                        QStringLiteral("^/([A-Za-z0-9](?:[A-Za-z0-9-]{0,37}[A-Za-z0-9])?)/?$")};
                    const auto match=githubPath.match(candidate.path());
                    if(candidate.scheme()==QStringLiteral("https")
                        && candidate.host()==QStringLiteral("github.com")
                        && candidate.port()==-1 && candidate.userInfo().isEmpty()
                        && candidate.query().isEmpty() && candidate.fragment().isEmpty()
                        && match.hasMatch()) {
                        publicUrl=QStringLiteral("https://github.com/")+match.captured(1);
                        if(handle.isEmpty())handle=match.captured(1);
                    }
                }
                if (provider == QStringLiteral("linkedin")) {
                    const QString profileUrl = json.value(QStringLiteral("profile_url")).toString();
                    const QUrl url{profileUrl};
                    static const QRegularExpression profilePath{
                        QStringLiteral("^/in/[A-Za-z0-9_-]{3,100}/?$")};
                    static const QRegularExpression vanity{
                        QStringLiteral("^[A-Za-z0-9_-]{3,100}$")};
                    static const QRegularExpression verifiedRedirect{
                        QStringLiteral("^/profile-thirdparty-redirect/[-A-Za-z0-9_%.]{1,1024}$")};
                    if (url.scheme() == QStringLiteral("https")
                        && (url.host() == QStringLiteral("linkedin.com")
                            || url.host() == QStringLiteral("www.linkedin.com"))
                        && url.port() == -1 && url.userInfo().isEmpty()
                        && url.query().isEmpty() && url.fragment().isEmpty()
                        && (profilePath.match(url.path()).hasMatch()
                            || verifiedRedirect.match(url.path()).hasMatch())) {
                        publicUrl = QStringLiteral("https://www.linkedin.com")
                            + url.path();
                    } else if (vanity.match(handle).hasMatch()) {
                        publicUrl = QStringLiteral("https://www.linkedin.com/in/") + handle;
                    }
                }
                current.push_back(QVariantMap{
                    {QStringLiteral("provider"), provider},
                    {QStringLiteral("subject"), subject},
                    {QStringLiteral("displayName"),
                        json.value(QStringLiteral("display_name")).toString()},
                    {QStringLiteral("username"), handle},
                    {QStringLiteral("profileUrl"), publicUrl},
                    {QStringLiteral("manualProfileUrl"), provider == QStringLiteral("linkedin")
                        ? ([&] { const QString key = manualLinkedInSettingKey();
                            return key.isEmpty() || !m_settings ? QString{} : m_settings->value(key).toString(); }())
                        : QString{}},
                });
            }
            if (!linkedFid || farcasterClaims != 1) {
                clearAccountGrant();
                m_error = QStringLiteral(
                    "This OpenProof identity is not linked to the active Farcaster FID.");
                emit stateChanged();
                return;
            }
            m_connections = std::move(current);
            m_verified = true;
            m_cachedSnapshot = false;
            m_bookmarkPoll.start();
            if(!m_cloudDeviceVerified)bootstrapAccountSession();
            if (m_cloudServiceAvailable) {
                reconcileLinkedIn();
                pumpBookmarkChanges();
                pumpDraftChanges();
            }
            else
                checkCloudService();
            saveCachedConnections();
            publishVerifiedConnectionsSnapshot();
            m_error.clear();
            // A LinkedIn reauthorization begins with an already linked account.
            // It succeeds only when the new provider-backed URL is observed,
            // not merely because the old OpenProof subject is still connected.
            bool linkedInUrlReady = false;
            for (const auto& connection : m_connections) {
                const auto item = connection.toMap();
                if (item.value(QStringLiteral("provider")).toString() == QStringLiteral("linkedin")
                    && !item.value(QStringLiteral("profileUrl")).toString().isEmpty()) {
                    linkedInUrlReady = true;
                    break;
                }
            }
            if (!m_pendingProvider.isEmpty() && isConnected(m_pendingProvider)
                && (!m_reconnectingLinkedIn || linkedInUrlReady)) {
#if defined(Q_OS_WASM)
                // Only a server-confirmed OpenProof link closes the browser
                // window; browser redirect/204 alone is not a success signal.
                closeGenycasterConnectionWindow();
#endif
                finishAction();
            }
            emit stateChanged();
        });
}

bool OpenProofConnectionsController::isConnected(
    const QString& provider, const QString& subject) const
{
    for (const auto& entry : m_connections) {
        const auto item = entry.toMap();
        if (item.value(QStringLiteral("provider")).toString() == provider
            && (subject.isEmpty()
                || item.value(QStringLiteral("subject")).toString() == subject)) return true;
    }
    return false;
}

void OpenProofConnectionsController::finishAction(QString error)
{
#if defined(Q_OS_WASM)
    // The result is established by the authenticated connections response,
    // not by any redirect or an untrusted message from the popup.
    closeGenycasterConnectionWindow();
#endif
    m_actionBusy = false;
    m_connectionPoll.stop();
    m_pendingProvider.clear();
    m_reconnectingLinkedIn = false;
    m_remainingPolls = 0;
    m_error = std::move(error);
    emit stateChanged();
}

void OpenProofConnectionsController::connectProvider(const QString& provider)
{
    // Only server-verified GenyCaster Pro may initiate new external links.
    // Disconnect/revoke remains available to every account for safety.
    const auto entitlement = proEntitlements();
    if (entitlement.value(QStringLiteral("status")).toString()
            != QStringLiteral("verified")
        || !entitlement.value(QStringLiteral("eligible")).toBool()) {
        m_error = QStringLiteral("GenyCaster Pro is required to connect an external account.");
        emit stateChanged();
        return;
    }
    const bool alreadyLinked = isConnected(provider);
    if (!m_verified || m_actionBusy || m_request || !m_providers.contains(provider)
        || (alreadyLinked && provider != QStringLiteral("linkedin"))) return;
    // Signed web3 connections have a distinct SIWE/SIWF contract; never
    // pretend their provider is a redirect OAuth account.
    if (!QStringList{QStringLiteral("x"), QStringLiteral("github"),
                     QStringLiteral("google"), QStringLiteral("linkedin"),
                     QStringLiteral("telegram")}.contains(provider)) {
        m_error = QStringLiteral("This provider requires a separate signed wallet or Farcaster proof.");
        emit stateChanged();
        return;
    }
#if defined(Q_OS_WASM)
    if (prepareGenycasterConnectionWindow() == 0) {
        m_error = QStringLiteral("The browser blocked secure account approval. Allow popups for Genycaster and retry.");
        emit stateChanged();
        return;
    }
#endif
    m_actionBusy = true;
    m_reconnectingLinkedIn = alreadyLinked && provider == QStringLiteral("linkedin");
    m_pendingProvider = provider;
    m_error.clear();
    emit stateChanged();
    sendAccountRequest(gatewayActionUrl(QStringLiteral("/handoff")),
        QJsonDocument(QJsonObject{{QStringLiteral("provider"), provider}})
            .toJson(QJsonDocument::Compact),
        [this, provider](const int status, const QByteArray& payload) {
            const auto parsed = QJsonDocument::fromJson(payload).object();
            const QUrl url{parsed.value(QStringLiteral("handoff_url")).toString()};
            if (status != 200 || !trustedHttpsEndpoint(m_browserConnectionBaseUrl)
                || url.scheme() != m_browserConnectionBaseUrl.scheme()
                || url.host() != m_browserConnectionBaseUrl.host()
                || url.port() != m_browserConnectionBaseUrl.port()
                || url.path() != m_browserConnectionBaseUrl.path() + QStringLiteral("/account/connections/handoff")
                || !url.hasQuery() || !QUrlQuery{url}.hasQueryItem(QStringLiteral("ticket"))
                || !trustedHttpsEndpoint(url.adjusted(QUrl::RemoveQuery))) {
                finishAction(QStringLiteral("Could not create a secure OpenProof connection."));
                return;
            }
            // OAuth consent itself belongs to the identity provider; the
            // Genycaster drawer owns initiation, polling and final status.
            // The WASM window was created synchronously on the initial click.
            bool opened = false;
#if defined(Q_OS_WASM)
            const QByteArray destination = url.toString(QUrl::FullyEncoded).toUtf8();
            opened = navigateGenycasterConnectionWindow(destination.constData()) != 0;
#else
            opened = QDesktopServices::openUrl(url);
#endif
            if (!opened) {
                finishAction(QStringLiteral("Could not open the provider. Allow popups and retry."));
                return;
            }
            m_remainingPolls = 40;
            m_connectionPoll.start();
            emit stateChanged();
        });
}

void OpenProofConnectionsController::disconnectProvider(
    const QString& provider, const QString& subject)
{
    if (!m_verified || m_actionBusy || m_request || !isConnected(provider, subject)
        || provider == QStringLiteral("farcaster") || subject.isEmpty()
        || subject.startsWith(QStringLiteral("server-confirmed:"))) return;
    m_actionBusy = true;
    m_error.clear();
    emit stateChanged();
    sendAccountRequest(gatewayActionUrl(QStringLiteral("/disconnect")),
        QJsonDocument(QJsonObject{{QStringLiteral("provider"), provider},
                                 {QStringLiteral("subject"), subject}})
            .toJson(QJsonDocument::Compact),
        [this](const int status, const QByteArray& payload) {
            const auto parsed = QJsonDocument::fromJson(payload).object();
            if (status != 200 || !parsed.value(QStringLiteral("disconnected")).toBool()) {
                finishAction(QStringLiteral("OpenProof refused the disconnect request."));
                return;
            }
            finishAction();
            refreshConnections();
        });
}

void OpenProofConnectionsController::fetchFeedback()
{
    if (m_feedbackRead) return;
    if (!m_viewerFid || !cloudAuthorizationReady() || !trustedHttpsEndpoint(m_cloudUrl)) {
        m_feedbackError = QStringLiteral("authentication_required");
        emit feedbackChanged();
        return;
    }
    QUrl url = m_cloudUrl;
    url.setPath(QStringLiteral("/api/v1/cloud/feedback"));
    url.setQuery(QString{});
    QNetworkRequest request{url};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(12'000);
    request.setRawHeader("Accept", "application/json");
    authorizeCloudRequest(request);
    auto* const reply = m_network.get(request);
    m_feedbackRead = reply;
    m_feedbackError.clear();
    emit feedbackChanged();
    const auto generation = m_grantGeneration;
    const auto viewer = m_viewerFid;
    connect(reply, &QNetworkReply::finished, this, [this, reply, generation, viewer] {
        if (m_feedbackRead != reply) { reply->deleteLater(); return; }
        m_feedbackRead.clear();
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        // abort() can synchronously finish a closed reply. Do not
        // read an unreadable QIODevice or adopt another account's results.
        const QByteArray bytes = status == 200 && reply->isReadable()
            // Owner-only history now includes full report text and notes.
            // Up to 30 bounded reports may exceed the old 32 KiB cap.
            && reply->bytesAvailable() <= 512 * 1024 ? readOpenReply(reply) : QByteArray{};
        reply->deleteLater();
        if (viewer != m_viewerFid || generation != m_grantGeneration) return;
        const auto doc = QJsonDocument::fromJson(bytes);
        if (status == 200 && doc.isObject()
            && doc.object().value(QStringLiteral("stats")).isObject()
            && doc.object().value(QStringLiteral("reports")).isArray()) {
            m_feedbackStats = doc.object().value(QStringLiteral("stats")).toObject().toVariantMap();
            m_feedbackReports = doc.object().value(QStringLiteral("reports")).toArray().toVariantList();
            m_feedbackError.clear();
        } else {
            m_feedbackError = status == 401 ? QStringLiteral("authentication_required")
                                            : QStringLiteral("feedback_unavailable");
        }
        emit feedbackChanged();
    });
}

void OpenProofConnectionsController::submitFeedback(
    const QString& category, const int sentiment,
    const QString& message, const QString& route)
{
    if (m_feedbackWrite) return;
    m_feedbackSubmitted = false;
    const QString body = message.trimmed();
    const QStringList allowed{QStringLiteral("bug"), QStringLiteral("performance"),
                              QStringLiteral("improvement"), QStringLiteral("idea")};
    if (!allowed.contains(category) || sentiment < 1 || sentiment > 5
        || body.length() < 10 || body.length() > 4000) {
        m_feedbackError = QStringLiteral("invalid_feedback");
        emit feedbackChanged();
        return;
    }
    if (!m_viewerFid || !cloudAuthorizationReady() || !trustedHttpsEndpoint(m_cloudUrl)) {
        m_feedbackError = QStringLiteral("authentication_required");
        emit feedbackChanged();
        return;
    }
    QUrl url = m_cloudUrl;
    url.setPath(QStringLiteral("/api/v1/cloud/feedback"));
    url.setQuery(QString{});
    QNetworkRequest request{url};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(15'000);
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    request.setRawHeader("Accept", "application/json");
    authorizeCloudRequest(request);
    const QJsonObject payload{
        {QStringLiteral("category"), category},
        {QStringLiteral("sentiment"), sentiment},
        {QStringLiteral("message"), body},
        {QStringLiteral("platform"), QSysInfo::productType().left(32)},
        {QStringLiteral("appVersion"), QCoreApplication::applicationVersion().left(40)},
        {QStringLiteral("route"), route.left(96)}
    };
    auto* const reply = m_network.post(request, QJsonDocument{payload}.toJson(QJsonDocument::Compact));
    m_feedbackWrite = reply;
    m_feedbackError.clear();
    emit feedbackChanged();
    const auto generation = m_grantGeneration;
    const auto viewer = m_viewerFid;
    connect(reply, &QNetworkReply::finished, this, [this, reply, generation, viewer, body] {
        if (m_feedbackWrite != reply) { reply->deleteLater(); return; }
        m_feedbackWrite.clear();
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        // Only a server-confirmed 201 may place the submitted message in history.
        // This prevents the newly submitted report disappearing while its GET
        // refresh is pending (or a previous history GET is still in flight).
        const QByteArray confirmationBytes = status == 201 && reply->isReadable()
            && reply->bytesAvailable() <= 16 * 1024 ? readOpenReply(reply) : QByteArray{};
        reply->deleteLater();
        if (viewer != m_viewerFid || generation != m_grantGeneration) return;
        m_feedbackSubmitted = status == 201;
        m_feedbackError = status == 201 ? QString{}
            : status == 429 ? QStringLiteral("feedback_limit_reached")
            : status == 400 ? QStringLiteral("invalid_feedback")
            : status == 401 ? QStringLiteral("authentication_required")
            : QStringLiteral("feedback_unavailable");
        if (m_feedbackSubmitted) {
            const auto confirmation = QJsonDocument::fromJson(confirmationBytes);
            if (confirmation.isObject()
                && confirmation.object().value(QStringLiteral("report")).isObject()) {
                auto report = confirmation.object().value(QStringLiteral("report")).toObject().toVariantMap();
                // Older API versions returned the ID/status but omitted the
                // text. The submitted body is safe to show only after 201.
                if (report.value(QStringLiteral("message")).toString().isEmpty())
                    report.insert(QStringLiteral("message"), body);
                const QString reportId = report.value(QStringLiteral("id")).toString();
                if (!reportId.isEmpty()) {
                    bool alreadyPresent = false;
                    for (const auto& existing : m_feedbackReports) {
                        if (existing.toMap().value(QStringLiteral("id")).toString() == reportId) {
                            alreadyPresent = true;
                            break;
                        }
                    }
                    if (!alreadyPresent) m_feedbackReports.prepend(report);
                }
            }
        }
        emit feedbackChanged();
        if (m_feedbackSubmitted) {
            // Do not let an older in-flight GET replace a newly confirmed report.
            cancelNetworkReply(m_feedbackRead, this);
            fetchFeedback();
        }
    });
}
