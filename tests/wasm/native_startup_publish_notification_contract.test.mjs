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
        assert.match(prefix,/shortcut: ""/);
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
