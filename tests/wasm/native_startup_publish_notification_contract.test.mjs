import test from 'node:test';
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
const read=p=>readFileSync(new URL('../../'+p,import.meta.url),'utf8');
test('composer publication cannot be triggered by a keyboard shortcut or accidental focus',()=>{
    const drawer=read('ui/components/composer/ComposerDrawer.qml');
    assert.doesNotMatch(drawer,/sequence: "(Ctrl|Meta)\+Return"/);
    const calls=[...drawer.matchAll(/onClicked: root\.publishCurrent\(\)/g)];
    assert.equal(calls.length,2);
    for(const call of calls){
        const prefix=drawer.slice(call.index-120,call.index);
        assert.match(prefix,/focusPolicy: Qt.NoFocus/);
        assert.doesNotMatch(prefix,/shortcut\s*:/);
    }
    assert.match(drawer,/function publishCurrent\(\) \{\s*if \(!root.opened \|\| root.closingBrowserEditors\) return/);
    assert.match(drawer,/visualEditor.focusFirstEditor\(\)/);
    assert.match(read('ui/components/composer/RichTextEditor.qml'),/editor.focusEditing\(\)/);
});
test('desktop and mobile startup block input until the shell and account have settled',()=>{
    const main=read('ui/components/shell/Main.qml');
    assert.match(main,/nativeStartup: nativeDesktop \|\| nativeMobile/);
    assert.match(main,/shellLoader.status !== Loader.Ready/);
    assert.match(main,/!presentationBridge.authenticationStateObserved/);
    assert.match(main,/enabled: !rootWindow.startupPending/);
    assert.match(main,/nativeMobile \? Screen.width/);
    assert.match(main,/nativeMobile \? Screen.height/);
    const bootstrap=read('ui/app/main.cpp');
    assert.match(bootstrap,/installEventFilter\(new AndroidBackDispatcher\{mainWindow\}\)/);
    assert.match(bootstrap,/m_window->findChild<QObject\*>\(QStringLiteral\("appShell"\)\)/);
});
test('macOS companion schedules native Notification Center delivery and acknowledges only acceptance',()=>{
    const receiver=read('ui/app/platform/push/desktop_session_receiver.cpp');
    const native=read('ui/app/platform/push/macos_receiver_notifications.mm');
    assert.match(native,/UNUserNotificationCenter.currentNotificationCenter/);
    assert.match(native,/UNNotificationPresentationOptionBanner \| UNNotificationPresentationOptionList/);
    assert.match(native,/addNotificationRequest:request withCompletionHandler/);
    assert.match(native,/UNAuthorizationStatusNotDetermined/);
    assert.match(native,/if \(!current\) clearMacReceiverNotifications\(event\)/);
    assert.match(native,/if \(owned\(item.request.identifier\)\)/);
    const branch=receiver.slice(receiver.indexOf('m_macPresenting=true;'),receiver.indexOf('// The Qt tray API does not report OS acceptance'));
    assert.match(branch,/if\(!accepted\)/);
    assert.match(branch,/session::write\(QStringLiteral\("last-event"\),receipt\)/);
    assert.match(branch,/preview==session::read\(QStringLiteral\("preview"\)\)/);
    assert.match(read('properties/DesktopSessionPush.cmake'),/-framework UserNotifications/);
});
test('root CMake is a platform-neutral phase composition',()=>{
    const root=read('CMakeLists.txt');
    assert.doesNotMatch(root,/\b(?:APPLE|ANDROID|IOS|WIN32|EMSCRIPTEN)\b/);
    assert.ok(root.indexOf('include(properties/PreProject.cmake)')<root.indexOf('project(Genycaster'));
    assert.match(root,/genycaster_platform\(DEPENDENCIES\)/);
    assert.match(read('properties/macOS/Generator.cmake'),/CMAKE_GENERATOR STREQUAL "Xcode"/);
    for(const target of ['Android','iOS','macOS','Linux','Windows','WebAssembly'])
        assert.match(read('properties/BuildPlatform.cmake'),new RegExp('properties/'+target+'/Build\\.cmake'));
});

test('Android uses a single branded system cover on API 31+ and a sticky Qt cover on older versions',()=>{
    const manifest=read('properties/Android/AndroidManifest.xml');
    const main=read('ui/components/shell/Main.qml');
    const bootstrap=read('ui/app/main.cpp');
    assert.match(manifest,/android.app.splash_screen_sticky/);
    assert.match(manifest,/@drawable\/geny_startup/);
    assert.match(main,/Qt.platform.os !== "android" \|\| rootWindow.startupFailed/);
    assert.match(bootstrap,/QNativeInterface::QAndroidApplication::hideSplashScreen\(systemSplash \? 0 : duration\)/);
    assert.match(bootstrap,/activity.callMethod<void>\("finishGenyStartup"/);
    const activity=read('properties/Android/src/com/genyleap/genycaster/GenyActivity.java');
    assert.match(activity,/getSplashScreen\(\).setOnExitAnimationListener/);
    assert.match(activity,/if \(frameReady\) dismissSystemSplash\(\)/);
    assert.match(activity,/frameReady = true/);
    assert.match(manifest,/android:name="\.GenyActivity"/);
    const modern=read('properties/Android/res/drawable-v31/geny_startup.xml');
    assert.match(modern,/@android:color\/transparent/);
    assert.doesNotMatch(modern,/@drawable\/geny_launch_mark/);
    assert.match(read('properties/Android/res/values-v31/geny_startup.xml'),/windowBackground">@color\/geny_startup_background/);
    assert.match(bootstrap,/setSystemBarsAppearance/);
    assert.match(read('properties/Android/res/values-v31/geny_startup.xml'),/windowSplashScreenAnimatedIcon/);
});
test('desktop notifications use the main application without launching a receiver process',()=>{
    const bridge=read('ui/app/platform/push/desktop_session_bridge.cpp');
    const receiver=read('ui/app/platform/push/desktop_session_receiver.cpp');
    const bootstrap=read('ui/app/main.cpp');
    const cmake=read('properties/DesktopSessionPush.cmake');
    assert.match(bridge,/receiver=createDesktopSessionReceiver/);
    assert.doesNotMatch(bridge,/QProcess|startDetached/);
    assert.doesNotMatch(receiver,/QCoreApplication::quit\(|startDetached|int main\(/);
    assert.match(receiver,/installMacReceiverNotifications/);
    assert.match(bootstrap,/DesktopSessionBridge::setPresentationHandlers/);
    assert.match(cmake,/target_sources\(genycaster PRIVATE/);
    assert.doesNotMatch(cmake,/add_executable|genycaster_notify/);
});

test('startup motion is one readiness-gated cover, with native Android exit and reduced-motion support',()=>{
    const main=read('ui/components/shell/Main.qml');
    assert.match(main,/visible: rootWindow.startupPending \|\| opacity > 0/);
    assert.match(main,/enabled: !rootWindow.startupPending && \(!startupSurface \|\| !startupSurface.visible\)/);
    assert.match(main,/startupEntranceDuration: Theme.reduceMotion \? 0 : 300/);
    assert.match(main,/startupExitDuration: Theme.reduceMotion \? 0 : 240/);
    assert.match(main,/nativeStartup && Qt.platform.os !== "android"/);
    assert.match(read('properties/Android/res/drawable-v31/geny_system_splash_mark.xml'),/<animated-vector/);
    assert.match(read('ui/wasm/genycaster-shell.html'),/@keyframes boot-logo-enter/);
});

test('startup bindings tolerate a Loader or cover being destroyed',()=>{
    const main=read('ui/components/shell/Main.qml');
    const expr=main.match(/readonly property bool startupFailed: (.*)/)[1];
    const evaluate=new Function('startupRuntimeFailed','shellLoader','Loader','return '+expr);
    assert.equal(evaluate(false,null,{Error:3}),false);
    assert.equal(evaluate(true,null,{Error:3}),true);
    assert.equal(evaluate(false,{status:3},{Error:3}),true);
});
