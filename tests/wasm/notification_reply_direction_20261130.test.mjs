import test from 'node:test';
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
const source=readFileSync(new URL('../../ui/components/feed/NotificationSurface.qml',import.meta.url),'utf8');
const root={accountFid:42};
const tr=id=>({arg:name=>id+':'+name,toString:()=>id});
for(const name of ['authoredContentMatches','isReplyToViewer','hasReplyContext','replyTargetName','replyTargetAvatar','replyTargetText','replyPayload']) {
 const match=source.match(new RegExp('function '+name+'\\(row\\) \\{([\\s\\S]*?)\\n    \\}'));
 assert.ok(match,name);
 root[name]=new Function('root','qsTrId','row',match[1]).bind(null,root,tr);
}
test('inbound reply, outgoing self-event and mention directed elsewhere remain distinct',()=>{
 const inbound={kind:'reply',actorFid:7,castAuthorFid:7,parentAuthorFid:42,castId:'reply',castParentId:'original',castText:'answer'};
 assert.equal(root.isReplyToViewer(inbound),true);
 assert.equal(String(root.replyTargetText(inbound)),'genycaster.notifications.in_reply_to_your_cast');
 assert.equal(root.replyPayload(inbound).castId,'reply');
 assert.equal(root.replyPayload(inbound).authorFid,7);
 const outgoing={...inbound,actorFid:42,castAuthorFid:42,parentAuthorFid:7};
 assert.equal(root.isReplyToViewer(outgoing),false);
 const mention={...inbound,kind:'mention',parentAuthorFid:9,parentAuthor:'other'};
 assert.equal(root.isReplyToViewer(mention),false);
 assert.equal(root.replyTargetText(mention),'genycaster.cast.replying_to_value:other');
 assert.equal(root.replyTargetAvatar(mention),'');
});
test('mismatched actor and cast are not displayed or targeted as a received reply',()=>{
 const wrong={kind:'reply',actorFid:7,castAuthorFid:42,castId:'original',castText:'my text'};
 assert.equal(root.authoredContentMatches(wrong),false);
 assert.equal(root.isReplyToViewer(wrong),false);
 assert.equal(root.replyPayload(wrong),null);
});
test('layout renders authored cast as primary text and engagement as secondary preview',()=>{
 assert.match(source,/font.pixelSize: castExcerpt.isEngagement \? Theme.typeMetaSize : Theme.typeBodySize/);
 assert.match(source,/visible: castExcerpt.isEngagement && mediaUrl.length > 0/);
 assert.match(source,/onClicked: root.replyRequested\(root.replyPayload/);
 assert.match(source,/notificationRow.showCastContent && String\(notificationRow.modelData.castText/);
});
