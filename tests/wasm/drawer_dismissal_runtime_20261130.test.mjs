import test from 'node:test';
import assert from 'node:assert/strict';
import {existsSync, readFileSync, mkdtempSync, rmSync, writeFileSync} from 'node:fs';
import {tmpdir} from 'node:os';
import {join} from 'node:path';
import {spawnSync} from 'node:child_process';

const read = p => readFileSync(new URL('../../'+p, import.meta.url), 'utf8');
const drawer = read('ui/components/controls/GenyDrawer.qml');
const filter = read('ui/components/feed/ContentFilterSheet.qml');
const runner = process.env.GENYCASTER_QMLTESTRUNNER || '/opt/genycaster/Qt/6.12.0/gcc_64/bin/qmltestrunner';

test('filter uses native interactive dismissal without applying staged values', () => {
  assert.match(filter,/interactive: true/);
  assert.match(filter,/onOpened: resetDraft\(\)/);
  assert.match(drawer,/blockInput: !control.interactive/);
  assert.match(drawer,/closePolicy: Popup.CloseOnEscape \| Popup.CloseOnPressOutside/);
});

// Run production GenyDrawer QML with lightweight substitutes for visual-only
// components. Qt Quick Test delivers actual mouse and touch events to Qt Drawer.
test('native Qt drawer accepts outside mouse/touch, handle swipe and preserves content taps',
 {timeout:20000,skip:!existsSync(runner)}, () => {
  const dir=mkdtempSync(join(tmpdir(),'genycaster-drawer-input-'));
  try {
    const write=(name,body)=>writeFileSync(join(dir,name),body);
    write('qmldir','singleton Theme 1.0 Theme.qml\n');
    write('Theme.qml',`pragma Singleton
import QtQuick
QtObject {
 property bool rtl: false
 property bool reduceMotion: true
 property int motionStandard: 100
 property int space2: 8
 property int space3: 12
 property int space5: 24
 property color surfaceElevated: "white"
 property color textTertiary: "gray"
 property int curveSheetFloating: 18
 property int curveSheet: 16
 property int curveDrawer: 12
 property real superellipseExponent: 4
 property int elevationNone: 0
 property bool dark: false
 property int materialSurfaceDuration: 120
}`);
    write('Superellipse.qml',`import QtQuick
Rectangle {
 property color fillColor: "transparent"
 property int borderWidth: 0
 property real curveDepth: 0
 color: fillColor
}`);
    write('PopupSurface.qml',`import QtQuick
Superellipse {
 property bool neonAmbient: false
 property bool neonInteractive: false
 property bool shadowEnabled: false
 property real exponent: 2
 property int elevation: 0
 property bool curveTopLeft: false
 property bool curveTopRight: false
 property bool curveBottomLeft: false
 property bool curveBottomRight: false
}`);
    // Use the real backdrop input handlers; replace only renderer context.
    write('DrawerBackdrop.qml',read('ui/components/visual/DrawerBackdrop.qml')
      .replace('import Farcaster.Client','import "."')
      .replaceAll('renderingController.profile','"balanced"'));
    write('GenyDrawer.qml',drawer.replace('import Farcaster.Client','import "."'));
    write('tst_drawer.qml',`import QtQuick
import QtQuick.Controls
import QtTest
Item {
 id: scene
 width: 480
 height: 720
 property int contentClicks: 0
 property int outsideClicks: 0
 MouseArea { anchors.fill: parent; onClicked: scene.outsideClicks++ }
 GenyDrawer {
   id: panel
   bottomSheet: true
   interactive: ${filter.match(/^\s*interactive:\s*(true|false)/m)[1]}
   width: bottomSheet ? scene.width : 250
   height: bottomSheet ? 400 : scene.height
   dimBackground: true
   contentItem: Item {
     Flickable {
       id: options
       anchors.left: parent.left
       anchors.right: parent.right
       anchors.top: parent.top
       height: 150
       clip: true
       contentWidth: width
       contentHeight: 600
       boundsBehavior: Flickable.StopAtBounds
       Column { Repeater { model: 12; delegate: Rectangle { width: options.width; height: 50; color: index % 2 ? "gray" : "white" } } }
     }
     Button { id: inner; anchors.horizontalCenter: parent.horizontalCenter; anchors.bottom: parent.bottom; text: "Option"; onClicked: scene.contentClicks++ }
   }
 }
 TestCase {
   name: "DrawerDismissal"
   when: windowShown
   function init() { panel.close(); tryCompare(panel,"visible",false); panel.bottomSheet=true; panel.open(); tryCompare(panel,"opened",true) }
   function cleanup() { panel.close(); tryCompare(panel,"visible",false) }
   function test_mobile_touch_outside() {
      touchEvent(scene).press(0,scene,100,100).commit()
      touchEvent(scene).release(0,scene,100,100).commit()
      tryCompare(panel,"visible",false)
      compare(scene.outsideClicks,0)
   }
   function test_desktop_outside() {
      panel.close(); tryCompare(panel,"visible",false); panel.bottomSheet=false; panel.open(); tryCompare(panel,"opened",true)
      mouseClick(scene,50,100)
      tryCompare(panel,"visible",false)
      compare(scene.outsideClicks,0)
   }
   function test_scroll_options() {
      const p=options.mapToItem(scene,options.width/2,120)
      const t=touchEvent(scene)
      t.press(0,scene,p.x,p.y).commit()
      for(let d=15;d<=90;d+=15){t.move(0,scene,p.x,p.y-d).commit(); wait(20)}
      t.release(0,scene,p.x,p.y-90).commit()
      tryVerify(()=>options.contentY>0)
      verify(panel.opened)
   }
   function test_inside_and_swipe() {
      const p=inner.mapToItem(scene,inner.width/2,inner.height/2)
      touchEvent(scene).press(0,scene,p.x,p.y).commit()
      touchEvent(scene).release(0,scene,p.x,p.y).commit()
      tryCompare(scene,"contentClicks",1)
      verify(panel.opened)
      const y=scene.height-panel.height+12
      const t=touchEvent(scene)
      t.press(0,scene,scene.width/2,y).commit()
      for(let d=30;d<=300;d+=30){t.move(0,scene,scene.width/2,y+d).commit(); wait(15)}
      t.release(0,scene,scene.width/2,y+300).commit()
      tryCompare(panel,"visible",false)
   }
 }
}`);
    const result=spawnSync(runner,['-input',dir],{
      encoding:'utf8',timeout:16000,
      env:{...process.env, QT_QPA_PLATFORM:'offscreen', QT_QUICK_BACKEND:'software'}
    });
    assert.equal(result.status,0,(result.stdout||'')+'\n'+(result.stderr||''));
    assert.match(result.stdout,/test_mobile_touch_outside\(\)/);
    assert.match(result.stdout,/test_desktop_outside\(\)/);
    assert.match(result.stdout,/test_inside_and_swipe\(\)/);
    assert.match(result.stdout,/test_scroll_options\(\)/);
  } finally {rmSync(dir,{recursive:true,force:true});}
});
