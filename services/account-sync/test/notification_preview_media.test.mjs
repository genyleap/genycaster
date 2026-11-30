import test from 'node:test';
import assert from 'node:assert/strict';
import {privatePreviewMedia} from '../notification_preview_media.mjs';

const avatar='https://i.imgur.com/avatar.png';
const preview={category:'reply',actor:'Alice',text:'Hello',avatar};
const plain={category:'reply',actor:'Alice',text:'Hello'};
const png=Buffer.from('iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mP8/x8AAwMCAO+jR1sAAAAASUVORK5CYII=','base64');
const gateway='https://media.example.test';

test('preview raster stays on the configured gateway and returns bytes, not a remote URL',async()=>{
    const result=await privatePreviewMedia(preview,gateway,async(url,options)=>{
        assert.equal(url.origin,gateway);
        assert.equal(url.pathname,'/v1/browser/images');
        assert.equal(url.searchParams.get('url'),avatar);
        assert.equal(options.redirect,'error');
        return new Response(png,{headers:{'content-type':'image/png'}});
    });
    assert.deepEqual(result,{...plain,avatar:{mime:'image/png',data:png.toString('base64')}});
});
test('unsafe avatar origins, query credentials, and failed gateway requests degrade to text',async()=>{
    for(const url of ['http://i.imgur.com/a.png','https://evil.test/a.png','https://i.imgur.com/a.png?secret=x','https://user@i.imgur.com/a.png']){
        assert.deepEqual(await privatePreviewMedia({...preview,avatar:url},gateway,()=>{throw Error('unexpected request');}),plain);
    }
    assert.deepEqual(await privatePreviewMedia(preview,gateway,async()=>{throw Error('offline');}),plain);
});
test('oversized, non-raster, and excessive dimensions degrade to text',async()=>{
    const huge=Buffer.from(png);huge.writeUInt32BE(257,16);
    for(const [body,mime] of [[Buffer.alloc(24577),'image/png'],[png,'image/svg+xml'],[huge,'image/png'],[Buffer.from('invalid'),'image/jpeg']]){
        assert.deepEqual(await privatePreviewMedia(preview,gateway,async()=>new Response(body,{headers:{'content-type':mime}})),plain);
    }
});
