import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { resolve } from 'node:path';
import { test } from 'node:test';

// Runtime binding functions live in a separate Qt composition unit to keep
// GCC C++26 module compilation bounded; test both halves as one read pipeline.
function readGenycasterMain() {
  return readFileSync(new URL('../../ui/app/main.cpp', import.meta.url), 'utf8') +
    '\n' + readFileSync(new URL('../../ui/app/runtime/bindings.cpp', import.meta.url), 'utf8');
}

const root = resolve(import.meta.dirname, '../..');
const read = path => readFileSync(resolve(root, path), 'utf8');

test('shell self-story avatar is declared and forwarded through the header', () => {
    const shell = read('ui/components/shell/AppShell.qml');
    const header = read('ui/components/home/HomeFeedHeader.qml');
    const strip = read('ui/components/feed/StoryStrip.qml');
    assert.match(shell, /ownAvatarUrl: String\(presentationBridge\.accountAvatarUrl/);
    assert.match(header, /property string ownAvatarUrl: ""/);
    assert.match(header, /StoryStrip \{[\s\S]*?ownAvatarUrl: root\.ownAvatarUrl/);
    assert.match(strip, /property string ownAvatarUrl: ""/);
});

test('first Following story is a clean, untruncated Add action', () => {
    const item = read('ui/components/feed/StoryItem.qml');
    assert.match(item, /visible: !root\.addStory \|\| root\.avatarUrl\.length > 0/);
    assert.match(item, /text: root\.addStory \? qsTrId\("genycaster\.home\.add_short"\) : root\.displayName/);
    assert.match(item, /elide: root\.addStory \? Text\.ElideNone : Text\.ElideRight/);
    assert.match(item, /visible: root\.addStory && root\.avatarUrl\.length === 0/);
    assert.match(item, /visible: root\.addStory && root\.avatarUrl\.length > 0/);
    assert.doesNotMatch(item, /visible: false\s+width: 20/);
});

test('notification list uses subtle superellipse cards and real category icons', () => {
    const ui = read('ui/components/feed/NotificationSurface.qml');
    assert.match(ui, /delegate: Item \{\s+id: notificationRow/);
    assert.match(ui, /id: notificationRow[\s\S]*?Superellipse \{/);
    assert.match(ui, /notificationRow.latestActivity[\s\S]*?Qt\.rgba\(Theme\.accent/);
    assert.doesNotMatch(ui, /id: kindBadge/);
    assert.match(ui, /text: notificationRow\.kindGlyph\s+color: notificationRow\.kindColor/);
    assert.match(ui, /text: notificationRow\.showCastContent && String\(notificationRow\.modelData\.castText \|\| ""\)\.length > 0/);
    assert.match(ui, /genycaster\.notifications\.content_unavailable/);
    assert.doesNotMatch(ui, /maximumLineCount: 14/);
});

test('activity, channels and mentions filter provider-backed notifications in the stable list', () => {
    const ui = read('ui/components/feed/NotificationSurface.qml');
    assert.match(ui, /readonly property var visibleRows: root\.filterKind === "all"/);
    assert.match(ui, /const source = root\.visibleRows \|\| \[\]/);
    assert.match(ui, /onFilterKindChanged: stableModelSyncTimer\.restart\(\)/);
    assert.match(ui, /onRowsChanged: stableModelSyncTimer\.restart\(\)/);
    assert.match(ui, /id: stableModelSyncTimer[\s\S]*?onTriggered: root\.requestStableModelSync\(\)/);
    assert.doesNotMatch(ui, /Qt\.callLater\(root\.requestStableModelSync\)/);
    assert.match(ui, /kind: "mention", title: qsTrId\("genycaster\.notifications\.filter_mentions"\)/);
    assert.match(ui, /kind: "channels", title: qsTrId\("genycaster\.notifications\.filter_channels"\)/);
    assert.match(ui, /category === "channels"[\s\S]*?row\.castChannel/);
    assert.match(ui, /category === "mention"[\s\S]*?root\.mentionsViewer\(row\)/);
    assert.match(ui, /function mentionsViewer\(row\)/);
    assert.doesNotMatch(ui, /kind: "reactions", title:/);
});

test('notification cast and quoted-parent media reach the UI without losing navigation', () => {
    const bridge = readGenycasterMain();
    const ui = read('ui/components/feed/NotificationSurface.qml');
    assert.match(bridge, /row\.insert\(QStringLiteral\("castEmbedUrl"\)/);
    assert.match(bridge, /row\.insert\(QStringLiteral\("parentEmbedUrl"\)/);
    assert.match(ui, /notificationImageUrl\(\s*notificationRow\.modelData\.castEmbedUrl\)/);
    assert.match(ui, /notificationImageUrl\(\s*notificationRow\.modelData\.parentEmbedUrl\)/);
    assert.match(ui, /root\.castRequested\(String\(notificationRow\.modelData\.parentCastId/);
    assert.match(ui, /if \(castId\.length > 0 && notificationRow\.showCastContent\) root\.castRequested\(castId\)/);
});

test('short Add and notification category strings are translated for every supported language', () => {
    for (const locale of ['ar_SA','de_DE','en_US','es_ES','fa_IR','fr_FR',
                           'hi_IN','ja_JP','ko_KR','pt_BR','ru_RU','zh_CN']) {
        const ts = read('ui/i18n/qml_' + locale + '.ts');
        for (const key of ['genycaster.home.add_short',
                           'genycaster.notifications.filter_activity',
                           'genycaster.notifications.filter_channels',
                           'genycaster.notifications.filter_mentions',
                           'genycaster.notifications.filtered_empty',
                           'genycaster.notifications.filtered_description',
                           'genycaster.notifications.load_more']) {
            assert.equal(ts.split('id="' + key + '"').length - 1, 1, locale + ':' + key);
        }
    }
});

test('story photo and border share superellipse geometry, with no protruding red arcs', () => {
    const item = read('ui/components/feed/StoryItem.qml');
    assert.doesNotMatch(item, /PathAngleArc|ShapePath|import QtQuick.Shapes/);
    assert.match(item, /curveDepth: root.frameCurveDepth/);
    assert.match(item, /avatarCurveDepth: root.avatarCurveDepth/);
    assert.match(item, /borderColor: root.addStory \|\| root.storyState === "active"/);
});

test('notification activity has bounded excerpts and semantic link/media previews', () => {
    const ui = read('ui/components/feed/NotificationSurface.qml');
    assert.match(ui, /readonly property var firstActor:/);
    assert.doesNotMatch(ui, /Repeater \{\s+model: parent.visibleActors/);
    assert.doesNotMatch(ui, /Layout.fillHeight: true\s+color: notificationRow.kindColor/);
    assert.match(ui, /id: castExcerpt/);
    assert.match(ui, /maximumLineCount: castExcerpt.isEngagement \? 3 : 9/);
    assert.match(ui, /LinkPreview \{/);
    assert.match(ui, /onOpenRequested: url => \{ if \(!presentationBridge\.openSharedLink\(url\)\) Qt\.openUrlExternally\(url\) \}/);
    assert.match(ui, /id: actorCountBadge/);
    assert.doesNotMatch(ui, /id: notificationLinkLoader/);
});
