#include "windows_push_bridge.hpp"
#include "receiver_policy.hpp"
#include <windows.h>
#include <appmodel.h>
#include <roapi.h>
#include <winrt/Microsoft.Windows.PushNotifications.h>
#include <winrt/Microsoft.Windows.AppLifecycle.h>
#include <winrt/Microsoft.Windows.AppNotifications.h>
#include <winrt/Microsoft.Windows.AppNotifications.Builder.h>
#include <winrt/Windows.Foundation.h>
#include <QCoreApplication>
#include <QFile>
#include <QLocale>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMetaObject>
#include <QPointer>
#include <QSettings>
#include <QUrl>
#include <QUrlQuery>
#include <QRegularExpression>
#include <QTimer>
#include <mutex>
#include <cstring>
#include <utility>

namespace genycaster::push {
namespace {
using namespace winrt::Microsoft::Windows::PushNotifications;
using namespace winrt::Microsoft::Windows::AppLifecycle;
using namespace winrt::Microsoft::Windows::AppNotifications;
using namespace winrt::Microsoft::Windows::AppNotifications::Builder;
using Wake=WindowsPushBridge::Wake;
using ChannelOperation=winrt::Windows::Foundation::IAsyncOperationWithProgress<
    PushNotificationCreateChannelResult,PushNotificationCreateChannelStatus>;
constexpr auto now=[] { return ReceiverPolicy::Clock::now(); };
constexpr auto bindingKey="nativePush/windows/subscription";
constexpr auto previousKey="nativePush/windows/previousEvent";
constexpr auto languageKey="nativePush/windows/language";
struct State {
    ReceiverPolicy policy;
    QPointer<WindowsPushBridge> receiver;
    std::function<void(Wake)> callback;
    std::function<void()> foreground;
    PushNotificationManager push{nullptr};
    AppNotificationManager toast{nullptr};
    PushNotificationChannel channel{nullptr};
    ChannelOperation operation{nullptr};
    winrt::event_token pushEvent{},toastEvent{};
    QString activation;
    bool installed{},registeredPush{},registeredToast{},rotate{true},apartmentOwned{};
};
State& state(){static State s;return s;}
std::mutex eventMutex;
QCoreApplication* eventTarget{};
void queue(std::function<void()> work)
{
    std::lock_guard lock(eventMutex);
    if(eventTarget)QMetaObject::invokeMethod(eventTarget,std::move(work),Qt::QueuedConnection);
}
class UserSettings final : public QSettings {
public:
    UserSettings():QSettings(QSettings::NativeFormat,QSettings::UserScope,
        QStringLiteral("Genycaster"),QStringLiteral("Genycaster")){setFallbacksEnabled(false);}
};
UserSettings settings(){return UserSettings{};}
[[nodiscard]] QString notificationText(const QString& key,const QSettings& store)
{
    static const auto catalogs=[] {
        QFile file(QStringLiteral(":/notify/notification_catalog.json"));
        return file.open(QIODevice::ReadOnly)&&file.size()<=65536
            ?QJsonDocument::fromJson(file.readAll()).object():QJsonObject{};
    }();
    auto tag=store.value(QString::fromLatin1(languageKey),QStringLiteral("en")).toString();
    if(tag==QStringLiteral("system"))tag=QLocale::system().name().section(QLatin1Char('_'),0,0);
    return catalogs.value(tag).toObject().value(key).toString(
        catalogs.value(QStringLiteral("en")).toObject().value(key).toString());
}
QString fromWinrt(const winrt::hstring& s){return QString::fromStdWString(std::wstring(s));}
winrt::hstring toWinrt(const QString& s){return winrt::hstring(s.toStdWString());}
bool packaged()
{
    UINT32 size=0;
    return GetCurrentPackageFullName(&size,nullptr)==ERROR_INSUFFICIENT_BUFFER;
}
bool validEndpoint(const QString& value)
{
    if(!jsonSafeWnsUri(value.toStdString()))return false;
    const QUrl url(value,QUrl::StrictMode);
    static const QRegularExpression host(QStringLiteral("^[a-z0-9-]+(?:[.][a-z0-9-]+)*[.]notify[.]windows[.]com$"));
    return url.isValid()&&url.scheme()==QStringLiteral("https")&&url.userInfo().isEmpty()
        &&url.port()==-1&&!url.hasFragment()&&host.match(url.host()).hasMatch()
        &&((!url.path().isEmpty()&&url.path()!=QStringLiteral("/"))||!QUrlQuery(url).queryItemValue(QStringLiteral("token")).isEmpty());
}
QString currentBinding(){return settings().value(QString::fromLatin1(bindingKey)).toString();}
void wake(Wake reason)
{
    auto& s=state();
    if(s.receiver&&s.callback)s.callback(reason);
}
void activate(const QString& id,const QString& event)
{
    if(!activationAllowed(id.toStdString(),event.toStdString(),currentBinding().toStdString()))return;
    auto& s=state();
    s.activation=QString::fromUtf8(QJsonDocument(QJsonObject{
        {QStringLiteral("subscriptionId"),id},{QStringLiteral("eventId"),event}}).toJson(QJsonDocument::Compact));
    if(s.foreground)s.foreground();
    wake(Wake::activation);
}
void toastActivated(const AppNotificationActivatedEventArgs& args)
{
    const auto values=args.Arguments();
    if(!values.HasKey(L"subscriptionId")||!values.HasKey(L"eventId"))return;
    activate(fromWinrt(values.Lookup(L"subscriptionId")),fromWinrt(values.Lookup(L"eventId")));
}
void processPayload(const QByteArray& bytes)
{
    if(bytes.size()>4096||!WindowsPushBridge::permitted())return;
    const auto object=QJsonDocument::fromJson(bytes).object();
    const auto version=object.value(QStringLiteral("version"));
    if(!version.isDouble()||(version.toInt()!=1&&version.toInt()!=2)||version.toDouble()!=version.toInt())return;
    const auto kind=object.value(QStringLiteral("kind")).toString();
    const auto id=object.value(QStringLiteral("subscriptionId")).toString();
    const auto event=object.value(QStringLiteral("eventId")).toString();
    auto store=settings();store.sync();
    const auto bound=store.value(QString::fromLatin1(bindingKey)).toString();
    auto& s=state();
    const auto disposition=s.policy.receive(std::to_string(version.toInt()),kind.toStdString(),
        id.toStdString(),event.toStdString(),bound.toStdString(),
        store.value(QString::fromLatin1(previousKey)).toString().toStdString(),true,now());
    if(disposition==Disposition::proof){wake(Wake::progress);return;}
    if(disposition!=Disposition::notify)return;
    // Only an opaque receipt and fixed generic text reach the OS notification.
    auto notification=AppNotificationBuilder()
        .AddArgument(L"subscriptionId",toWinrt(id)).AddArgument(L"eventId",toWinrt(event))
        .AddText(toWinrt(notificationText(QStringLiteral("title"),store)))
        .AddText(toWinrt(notificationText(QStringLiteral("activity"),store))).BuildNotification();
    s.toast.Show(notification);
    if(!event.isEmpty()){store.setValue(QString::fromLatin1(previousKey),event);store.sync();}
}
void processRaw(const PushNotificationReceivedEventArgs& args)
{
    const auto bytes=args.Payload();
    if(bytes.size()>4096)return;
    processPayload(QByteArray(reinterpret_cast<const char*>(bytes.data()),static_cast<qsizetype>(bytes.size())));
}
void cleanup()
{
    auto& s=state();
    {std::lock_guard lock(eventMutex);eventTarget=nullptr;}
    s.policy.cancel();
    try{if(s.operation)s.operation.Cancel();}catch(...){}
    s.operation=nullptr;
    // Unregister the process callbacks, not the cloud channel or permanent
    // COM mapping; the latter must remain available when the UI exits.
    try{if(s.registeredPush){s.push.PushReceived(s.pushEvent);s.push.Unregister();}}catch(...){}
    try{if(s.registeredToast){s.toast.NotificationInvoked(s.toastEvent);s.toast.Unregister();}}catch(...){}
    s.registeredPush=false;s.registeredToast=false;s.installed=false;s.channel=nullptr;s.push=nullptr;s.toast=nullptr;
    if(std::exchange(s.apartmentOwned,false))RoUninitialize();
}
bool installImpl()
{
    auto& s=state();
    if(s.installed)return true;
    if(!packaged())return false;
    // The normal Qt GUI owns an STA; the headless activation also uses STA.
    const HRESULT hr=RoInitialize(RO_INIT_SINGLETHREADED);
    if(FAILED(hr)&&hr!=RPC_E_CHANGED_MODE)return false;
    s.apartmentOwned=SUCCEEDED(hr);
    try {
        if(!PushNotificationManager::IsSupported()||!AppNotificationManager::IsSupported()){cleanup();return false;}
        s.push=PushNotificationManager::Default();s.toast=AppNotificationManager::Default();
        {std::lock_guard lock(eventMutex);eventTarget=QCoreApplication::instance();}
        s.toastEvent=s.toast.NotificationInvoked([](auto const&,const AppNotificationActivatedEventArgs& args){
            try{
                auto agile=winrt::make_agile(args);
                queue([agile]{try{toastActivated(agile.get());}catch(...){}});
            }catch(...){}
        });
        s.toast.Register();s.registeredToast=true;
        s.pushEvent=s.push.PushReceived([](auto const&,const PushNotificationReceivedEventArgs& args){
            try{
                const auto payload=args.Payload();
                if(payload.size()>4096)return;
                const QByteArray bytes(reinterpret_cast<const char*>(payload.data()),static_cast<qsizetype>(payload.size()));
                queue([bytes]{try{processPayload(bytes);}catch(...){}});
            }catch(...){}
        });
        s.push.Register();s.registeredPush=true;s.installed=true;
        QObject::connect(QCoreApplication::instance(),&QCoreApplication::aboutToQuit,[]{cleanup();});
        QObject::connect(QCoreApplication::instance(),&QObject::destroyed,[]{cleanup();});
        return true;
    }catch(...){cleanup();return false;}
}
}
std::optional<int> WindowsPushBridge::dispatchColdPush(int argc,char** argv)
{
    bool raw=false;
    for(int i=1;i<argc;++i)if(std::strcmp(argv[i],"----WindowsAppRuntimePushServer:")==0)raw=true;
    if(!raw)return std::nullopt;
    QCoreApplication app(argc,argv);
    if(!installImpl())return 3;
    int code=0;
    try{
        const auto args=AppInstance::GetCurrent().GetActivatedEventArgs();
        if(args.Kind()==ExtendedActivationKind::Push){
            const auto push=args.Data().as<PushNotificationReceivedEventArgs>();
            auto deferral=push.GetDeferral();
            try{processRaw(push);}catch(...){code=4;}
            deferral.Complete();
        }else code=5;
    }catch(...){code=4;}
    cleanup();
    return code;
}
void WindowsPushBridge::install()
{
    if(!installImpl())return;
    try{
        const auto args=AppInstance::GetCurrent().GetActivatedEventArgs();
        if(args.Kind()==ExtendedActivationKind::AppNotification)
            toastActivated(args.Data().as<AppNotificationActivatedEventArgs>());
    }catch(...){}
}
WindowsPushBridge::WindowsPushBridge(std::function<void(Wake)> callback)
{
    auto& s=state();s.receiver=this;s.callback=std::move(callback);
}
WindowsPushBridge::~WindowsPushBridge(){auto& s=state();s.receiver=nullptr;s.callback={};cancelAcquisition();}
void WindowsPushBridge::setForegroundHandler(std::function<void()> handler){state().foreground=std::move(handler);}
bool WindowsPushBridge::available(){return state().installed;}
bool WindowsPushBridge::permitted()
{
    try{return available()&&state().toast.Setting()==AppNotificationSetting::Enabled;}catch(...){return false;}
}
bool WindowsPushBridge::rotationPending(){return state().rotate;}
QString WindowsPushBridge::binding(){return currentBinding();}
bool WindowsPushBridge::acquire(bool requestPermission)
{
    Q_UNUSED(requestPermission);
    if(!available())return false;
    auto& s=state();const auto generation=s.policy.begin();
    if(!permitted()){
        s.policy.complete(generation,TokenStatus::denied,{},0,now());
        QTimer::singleShot(0,QCoreApplication::instance(),[]{wake(Wake::progress);});return true;
    }
    try{
        s.operation=s.push.CreateChannelAsync(winrt::guid(GENYCASTER_WNS_OBJECT_ID));
        s.operation.Completed([generation](const ChannelOperation& op,winrt::Windows::Foundation::AsyncStatus status){
            PushNotificationChannel channel{nullptr};
            try{
                if(status==winrt::Windows::Foundation::AsyncStatus::Completed){
                    const auto result=op.GetResults();
                    if(result.Status()==PushNotificationChannelStatus::CompletedSuccess)channel=result.Channel();
                }
            }catch(...){}
            queue([generation,channel]{
                    auto& s=state();if(!s.policy.isCurrent(generation))return;
                    QString uri;
                    try{if(channel)uri=fromWinrt(channel.Uri().ToString());}catch(...){}
                    const bool valid=validEndpoint(uri);
                    if(valid)s.channel=channel;
                    s.policy.complete(generation,valid?TokenStatus::success:TokenStatus::failed,
                        uri.toStdString(),0,now(),TokenFormat::wnsUri);
                    wake(Wake::progress);
                });
        });
        return true;
    }catch(...){s.policy.cancel();return false;}
}
QString WindowsPushBridge::takeToken(){return QString::fromStdString(state().policy.takeToken());}
QString WindowsPushBridge::takeProof(const QString& id){return QString::fromStdString(state().policy.takeProof(id.toStdString(),now()));}
QString WindowsPushBridge::takeActivation(){return std::exchange(state().activation,{});}
bool WindowsPushBridge::bind(const QString& id)
{
    auto& s=state();
    if(!permitted()||s.policy.bindingRotation(id.toStdString(),now())<0)return false;
    auto store=settings();store.setValue(QString::fromLatin1(bindingKey),id);
    store.remove(QString::fromLatin1(previousKey));store.sync();
    if(store.status()!=QSettings::NoError)return false;
    s.rotate=false;return true;
}
void WindowsPushBridge::cancelAcquisition()
{
    auto& s=state();s.policy.cancel();
    try{if(s.operation)s.operation.Cancel();}catch(...){}
    s.operation=nullptr;
}
void WindowsPushBridge::setLanguage(const QString& language)
{
    auto store=settings();
    store.setValue(QString::fromLatin1(languageKey),language);
    store.sync();
}
void WindowsPushBridge::clear()
{
    auto& s=state();cancelAcquisition();s.activation.clear();s.rotate=true;
    auto store=settings();store.remove(QString::fromLatin1(bindingKey));store.remove(QString::fromLatin1(previousKey));store.sync();
    try{if(s.channel)s.channel.Close();}catch(...){}
    s.channel=nullptr;
    try{if(s.toast)s.toast.RemoveAllAsync();}catch(...){}
}
}
