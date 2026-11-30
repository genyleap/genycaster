import test from 'node:test';
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
const read = path => readFileSync(new URL('../../'+path, import.meta.url), 'utf8');

test('editor emoji and sticker share bottom sheet geometry only in compact mode', () => {
  const composer = read('ui/components/composer/ComposerDrawer.qml');
  for (const name of ['EmojiPicker','StickerPicker']) {
    const picker = read('ui/components/composer/'+name+'.qml');
    assert.match(picker,/root\.sheetViewportHeight - root\.height/);
    assert.match(picker,/targets: \[sheetBackgroundOffset, sheetContentOffset\]/);
    assert.match(picker,/sheetPresentation && !Theme\.reduceMotion/);
  }
  assert.equal((composer.match(/sheetPresentation: root\.compact/g)||[]).length >= 2,true);
});
test('filters have explicit cancel without applying staged state', () => {
  const sheet = read('ui/components/feed/ContentFilterSheet.qml');
  assert.match(sheet,/showSheetClose: true\s+onCloseRequested: root\.close\(\)/);
  assert.match(sheet,/Popup\.CloseOnEscape \| Popup\.CloseOnPressOutside/);
  assert.match(sheet,/onOpened: resetDraft\(\)/);
});
test('mobile search uses full viewport and OS insets, share includes bottom inset', () => {
  const search = read('ui/components/navigation/SearchPalette.qml');
  assert.match(search,/height: parent \? \(root\.compact \? parent\.height/);
  assert.match(search,/root\.compact \? Qt\.BottomEdge : Qt\.TopEdge/);
  assert.match(search,/SafeArea\.margins\.bottom/);
  assert.match(read('ui/components/feed/EngagementBar.qml'),/bottomPadding: Theme\.space3 \+ \(parent \? Math\.max\(parent\.SafeArea\.margins\.bottom/);
});
test('entry positioning and bounded header retention are distinct from user scrolling', () => {
  const profile = read('ui/components/profile/ProfileSurface.qml');
  const explorer = read('ui/components/feed/FeedSurface.qml');
  assert.match(profile,/!root\.profileEntryResetActive/);
  assert.equal((profile.match(/inactiveRetentionMs: 15000/g)||[]).length,2);
  assert.match(explorer,/entryTopPending: false/);
  assert.match(explorer,/Math\.min\(isFinite\(origin\) \? origin : 0, Number\(readList\.headerItem\.y\)\)/);
  const up = read('ui/components/navigation/ScrollToTopButton.qml');
  assert.match(up,/NumberAnimation/);
  assert.match(up,/Easing\.InOutCubic/);
  assert.match(up,/function onMovementStarted\(\) \{ scrollMotion\.stop\(\) \}/);
  assert.match(up,/if \(Theme\.reduceMotion\)/);
});
test('cast URL hydration does not start a navigation intent', () => {
  const bridge = read('src/presentation/qt/presentation_bridge.cpp');
  const preview = bridge.split('QVariantMap PresentationBridge::requestCastLinkPreview')[1].split('bool PresentationBridge::openSharedLink')[0];
  assert.doesNotMatch(preview,/beginIntent|openCast\(/);
  assert.match(preview,/castLinkPreviewRequested/);
  assert.match(preview,/m_castLinkPreviewPending\.size\(\) >= 8/);
  assert.match(read('ui/components/media/EmbedPreview.qml'),/root\.castLinkPreview\.resolved \? root\.castLinkPreview : root\.embed/);
  const provider = read('src/providers/hypersnap/async_gateway.cpp').split('AsyncGateway::castByPermalink(')[1].split('AsyncGateway::recentFeed(')[0];
  assert.match(provider,/user\/search/);
  assert.match(provider,/std::ranges::find_if\(\*profiles, sameName\)/);
  assert.match(provider,/providerCursor/);
  assert.match(provider,/visited->insert/);
  assert.match(provider,/id.starts_with\(prefix\)/);
});
