import test from 'node:test';
import assert from 'node:assert/strict';
import {readFileSync,readdirSync} from 'node:fs';
const read=p=>readFileSync(p,'utf8');
test('notification controls live only in the responsive settings section',()=>{
 const settings=read('ui/components/settings/SettingsPopup.qml');
 const inbox=read('ui/components/feed/NotificationSurface.qml');
 assert.doesNotMatch(inbox,/pushPreferences|desktopAlertsRequested|pushEnabledRequested/);
 assert.match(settings,/section: 7/);
 assert.match(settings,/id: notificationSettingsPage/);
 assert.match(settings,/settingsPushToggle/);
 assert.match(settings,/desiredEnabled/);
 assert.match(settings,/setPushEnabled\(value\)/);
 for(const file of readdirSync('ui/i18n').filter(f=>/^qml_.*\.ts$/.test(f))){
  const xml=read('ui/i18n/'+file);
  for(const id of ['notifications','push_description','push_connecting','push_off','push_active','push_permission_needed','local_alerts','push_sources','push_sources_hint','push_delivery','push_source_unconfigured','push_example_quote','push_example_buzz','push_privacy','push_preview','push_preview_hint','push_preview_unavailable'])
   assert.ok(xml.includes('id="genycaster.settings.'+id+'"'),file+': '+id);
 }
});
test('default preference is principal scoped and distinct from actual registration',()=>{
 const cpp=read('ui/app/identity/connections.cpp');
 assert.match(cpp,/notifications\/push\/v1\/%1\/%2/);
 assert.match(cpp,/value\(pushIntentKey\(\)\+QStringLiteral\("\/enabled"\),true\)/);
 assert.match(cpp,/desiredEnabled/);
 assert.match(cpp,/clearPushPreferences\(\);\s*startPushOperation\(QStringLiteral\("disable"\)\)/);
 assert.match(cpp,/NativePushBridge::acquire\(action==QStringLiteral\("enable"\)\)/);
});

test('settings use neutral grouped rows and server-backed source choices',()=>{
 const settings=read('ui/components/settings/SettingsPopup.qml');
 const page=settings.slice(settings.indexOf('id: notificationSettingsPage'));
 assert.doesNotMatch(page,/delegate: GenyCheckRow/);
 assert.match(page,/NotificationSettingsGroup/);
 assert.match(page,/setPushSource\(modelData.key\)/);
 assert.match(page,/prefs.sources/);
});


test('notification settings fill available width and reflow without duplicate controls',()=>{
 const page=read('ui/components/settings/SettingsPopup.qml').split('id: notificationSettingsPage')[1];
 assert.doesNotMatch(page,/Math.min\(parent.width, Theme.scaleUi\(760\)\)/);
 assert.match(page,/id: notificationPrefsContent[\s\S]*?width: parent.width/);
 assert.match(page,/id: notificationSettingsGrid[\s\S]*?columns: !root.mobilePresentation[\s\S]*?\? 2 : 1/);
 assert.match(page,/uniformCellWidths: columns === 2/);
 assert.equal((page.match(/objectName: "settingsPushToggle"/g)||[]).length,1);
});


test('delivery and categories share heading metrics and disabled sources explain availability',()=>{
 const page=read('ui/components/settings/SettingsPopup.qml').split('id: notificationSettingsPage')[1];
 assert.match(page,/NotificationSettingsHeading\s*\{\s*objectName: "notificationDeliveryHeading"[\s\S]*?NotificationSettingsGroup\s*\{\s*objectName: "notificationDeliveryGroup"/);
 assert.match(page,/NotificationSettingsHeading\s*\{\s*objectName: "notificationCategoriesHeading"[\s\S]*?NotificationSettingsGroup\s*\{\s*objectName: "notificationCategoriesGroup"/);
 assert.match(page,/enabled: notificationPrefsContent.editable && sourceConfigured/);
 assert.match(page,/genycaster.settings.push_source_unconfigured/);
});


test('routine focus refresh is throttled and does not lock active settings',()=>{
 const cpp=read('ui/app/identity/connections.cpp');
 assert.match(cpp,/now-m_pushLastRefreshAt<300'000/);
 assert.match(cpp,/action!=QStringLiteral\("refresh"\)\|\|!m_pushPreferences.value\(QStringLiteral\("enabled"\)\).toBool\(\)/);
 assert.match(cpp,/if\(interactive\)\{m_pushPreferences.insert\(QStringLiteral\("busy"\),true\)/);
 assert.match(cpp,/m_pushDeferredAction=action/);
 assert.match(cpp,/m_pushLastRefreshAt=0;\s*m_pushDeferredAction.clear\(\)/);
});
test('activity rows own the interactive visual treatment; network choices stay compact',()=>{
 const settings=read('ui/components/settings/SettingsPopup.qml');
 const page=settings.split('id: notificationSettingsPage')[1];
 const source=page.split('objectName: "notificationSourcesHeading"')[1].split('objectName: "notificationCategoriesHeading"')[0];
 const categories=page.split('objectName: "notificationCategoriesGroup"')[1];
 assert.match(source,/NotificationSettingsGroup/);
 assert.match(source,/RadioButton/);
 assert.doesNotMatch(source,/uniformCellHeights|Theme.elevationControl|brands\/farcaster/);
 assert.match(source,/Accessible.description: sourceConfigured/);
 assert.match(categories,/leadingGlyph: modelData.glyph/);
 assert.match(categories,/description: modelData.example/);
 assert.match(page,/leadingGlyph: Theme.iconNotification/);
 assert.match(page,/leadingGlyph: Theme.iconSystem/);
 assert.match(settings,/notificationSwitch.enabled && notificationSwitch.down/);
 const control=read('ui/components/controls/GenySwitch.qml');
 assert.match(control,/visible: control.leadingGlyph.length > 0/);
 assert.match(control,/control.checked && control.enabled \? Theme.primarySurface/);
 assert.match(control,/duration: Theme.motionFast/);
 assert.match(page,/retryPushPreferences\(\)/);
});
test('desktop GUI startup and accessory reopen restore the main window',()=>{
 const main=read('ui/app/main.cpp');
 const desktop=read('ui/app/platform/desktop_background.cpp');
 const receiver=read('ui/app/platform/push/desktop_session_receiver.cpp');
 const cocoa=read('ui/app/platform/push/macos_receiver_activation.mm');
 assert.match(main,/qunsetenv\("QT_MAC_DISABLE_FOREGROUND_APPLICATION_TRANSFORM"\)/);
 assert.match(main,/desktopInstance.setWindow\(mainWindow\);\s*if\(desktopBackground\)desktopBackground->showMainWindow\(\)/);
 assert.match(desktop,/QEvent::ApplicationStateChange/);
 assert.match(receiver,/installMacReceiverReopen/);
 assert.match(cocoa,/kAEReopenApplication/);
 assert.match(receiver,/removeMacReceiverReopen/);
});

test('preview is explicit and capabilities never enter the QML preference model',()=>{
 const cpp=read('ui/app/identity/connections.cpp');
 const page=read('ui/components/settings/SettingsPopup.qml').split('id: notificationSettingsPage')[1];
 assert.match(page,/settingsPushPreviewToggle/);
 assert.match(page,/prefs.previewEnabled === true/);
 assert.match(page,/setPushPreview\(value\)/);
 assert.doesNotMatch(page,/previewCapability|preview_capability/);
 assert.match(cpp,/NativePushBridge::setPreview\(id,capability,origin\)/);
 assert.match(cpp,/capability.fill\(QChar\{\}\)/);
});

test('first-login browser permission is accessible without Settings and auto-enrollment cannot prompt',()=>{
 const shell=read('ui/components/shell/AppShell.qml');
 const cpp=read('ui/app/identity/connections.cpp');
 const js=read('ui/wasm/protocol-signer-pre.js');
 assert.match(shell,/objectName: "pushPermissionSetupBanner"/);
 assert.match(shell,/pushSetupPrefs.desiredEnabled === true/);
 assert.match(shell,/pushSetupPrefs.available === true/);
 assert.match(shell,/onClicked: openProofConnections.setPushEnabled\(true\)/);
 assert.match(cpp,/m_pushPreferences.value\(QStringLiteral\("permission"\)\).toString\(\)!=QStringLiteral\("granted"\)/);
 assert.match(js,/action==='auto-enable'&&pushClient\)task=pushClient.enable\(kinds,false\)/);
});
