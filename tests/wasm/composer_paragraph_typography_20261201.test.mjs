import test from "node:test";
import assert from "node:assert/strict";
import {readFileSync} from "node:fs";
const qml=readFileSync(new URL("../../ui/components/composer/RichTextEditor.qml",import.meta.url),"utf8");
test("visual editor projects theme line height without changing semantic text",()=>{
    const code=qml.match(/function paragraphMarkup\(body, data\) \{([\s\S]*?)\n    \}/)[1];
    const markup=new Function("body","data","Theme",code);
    const theme={typeBodyLineHeight:1.55,typeTitle3LineHeight:1.38};
    assert.equal(markup("A<br/>B",{kind:"paragraph"},theme),"<p style='margin:0;line-height:155%'>A<br/>B</p>");
    assert.equal(markup("Heading",{kind:"heading"},theme),"<p style='margin:0;line-height:138%'>Heading</p>");
    assert.match(markup("",{},theme),/-qt-paragraph-type:empty/);
    assert.match(qml,/font\.letterSpacing: 0/);
    assert.match(qml,/Theme.fontFamilyForText\(editor.getText\(0, editor.length\)\)/);
});
