import { componentPath } from './ui_component_paths.mjs';
import assert from 'node:assert/strict';
import test from 'node:test';
import {readFileSync} from 'node:fs';

const read = name => readFileSync(new URL('../../ui/components/' + componentPath(name), import.meta.url), 'utf8');

test('profile sort/filter shares the existing tab row instead of reserving an empty row', () => {
    const profile = read('ProfileSurface.qml');
    const headerStart = profile.indexOf('id: profileHeaderComponent');
    const delegateStart = profile.indexOf('delegate: Item {', headerStart);
    assert.ok(headerStart >= 0 && delegateStart > headerStart);
    const header = profile.slice(headerStart, delegateStart);

    assert.doesNotMatch(header, /id: profileSortFilter|id: profileTopicPicker/);
    assert.equal((header.match(/id: profileTabs/g) || []).length, 1);
    assert.match(header, /RowLayout \{\s+anchors\.fill: parent[\s\S]*?GenyTabStrip \{\s+id: profileTabs[\s\S]*?objectName: "mobileProfileFilterTrigger"/);
    assert.match(header, /objectName: "profileDesktopFilterTrigger"[\s\S]*?onClicked: profileFilterSheet\.open\(\)/);
    assert.doesNotMatch(header, /implicitHeight: 34 \+ Theme\.space1/);
    assert.match(header, /distribute: !root\.compact \|\| root\.profileContentWidth >= 530/);
    assert.match(header, /minimumTabWidth: root\.compact \? Theme\.scaleUi\(64\) : 68/);
    assert.match(header, /Layout\.fillWidth: true[\s\S]*?Layout\.minimumWidth: 0/);
    assert.match(header, /onActivated: tabId => root\.profileFeedRequested\(tabId\)/);
});

test('both chronological and popular metrics keep their original effective actions', () => {
    const profile = read('ProfileSurface.qml');
    const sheet = profile.slice(profile.indexOf('id: profileFilterSheet'), profile.indexOf('function openProfileEditor'));
    assert.match(sheet, /value:root\.profileFeed === "user-popular"\s*\? root\.popularMetric : root\.profileSortMode/);
    assert.match(sheet, /root\.popularMetric = \["all","likes","recasts","replies"\]\.includes\(values\.order\)/);
    assert.match(sheet, /root\.profileSortMode = values\.order === "oldest" \? "oldest" : "newest"/);
    assert.match(sheet, /root\.topicRequested\(String\(values\.topic \|\| ""\)/);
});

test('mobile floating dock preserves scroll clearance without a painted footer', () => {
    const shell = read('AppShell.qml');
    const footer = read('BottomNavigation.qml');
    assert.match(shell, /anchors\.bottomMargin: 0/);
    assert.match(read('FeedSurface.qml'), /bottomMargin: root\.compact\s+\? Math\.max\(96, root\.bottomOverlayInset \+ Theme\.space2\) : 0/);
    assert.match(read('ProfileSurface.qml'), /bottomMargin: root\.compact\s+\? Math\.max\(96, root\.bottomOverlayInset \+ Theme\.space2\) : 0/);
    assert.doesNotMatch(shell, /mobileBottomNavigation\.height \+ Theme\.space5/);
    assert.match(footer, /anchors\.topMargin: Qt\.platform\.os === "android" \? 4 : 8/);
    assert.match(footer, /objectName: "mobilePrimaryActionButton"/);
    assert.doesNotMatch(footer, /objectName: "mobileFooterBackground"/);
    assert.doesNotMatch(footer, /objectName: "mobileContentLowerEdge"/);
});
