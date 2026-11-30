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
  for(const id of ['notifications','push_description','push_connecting','push_off','push_active','push_permission_needed','local_alerts','push_sources','push_sources_hint','push_delivery','push_source_unconfigured'])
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
