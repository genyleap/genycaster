import test from 'node:test';
import assert from 'node:assert/strict';
import sharp from 'sharp';
import {privatePreviewMedia} from '../notification_preview_media.mjs';
const avatar='https://i.imgur.com/avatar.png';
const preview={category:'reply',actor:'Alice',text:'Hello',avatar};
const plain={category:'reply',actor:'Alice',text:'Hello'};
const gateway='https://media.example.test';
const raster=async(format='png',size=512)=>sharp({create:{width:size,height:size,channels:3,background:'#428875'}})[format]().toBuffer();
test('preview raster stays on configured gateway and returns normalized bounded JPEG bytes',async()=>{
    for(const [format,mime] of [['png','image/png'],['webp','image/webp'],['jpeg','image/jpeg']]){
        const source=await raster(format);
        const result=await privatePreviewMedia(preview,gateway,async(url,options)=>{
            assert.equal(url.origin,gateway);assert.equal(url.pathname,'/v1/browser/images');
            assert.equal(url.searchParams.get('url'),avatar);assert.equal(options.redirect,'error');
            return new Response(source,{headers:{'content-type':mime}});
        });
        assert.equal(result.avatar?.mime,'image/jpeg');
        const bytes=Buffer.from(result.avatar.data,'base64'),meta=await sharp(bytes).metadata();
        assert.ok(bytes.length<=24576);assert.equal(meta.width,128);assert.equal(meta.height,128);
        assert.deepEqual({...result,avatar:undefined},{...plain,avatar:undefined});
    }
});
test('unsafe avatar URLs and failed gateway requests degrade to text',async()=>{
    for(const url of ['http://i.imgur.com/a.png','https://evil.test/a.png','https://i.imgur.com/a.png?secret=x','https://user@i.imgur.com/a.png']){
        assert.deepEqual(await privatePreviewMedia({...preview,avatar:url},gateway,()=>{throw Error('unexpected request');}),plain);
    }
    assert.deepEqual(await privatePreviewMedia(preview,gateway,async()=>{throw Error('offline');}),plain);
});
test('oversized, invalid, mislabeled and excessive pixel inputs degrade to text',async()=>{
    const png=await raster(),huge=await raster('png',2050);
    for(const [body,mime] of [[Buffer.alloc(2097153),'image/png'],[png,'image/svg+xml'],[huge,'image/png'],[png,'image/jpeg'],[Buffer.from('invalid'),'image/jpeg']]){
        assert.deepEqual(await privatePreviewMedia(preview,gateway,async()=>new Response(body,{headers:{'content-type':mime}})),plain);
    }
});
test('avatar work is bounded and admission overflow preserves text',async()=>{
    let release;const gate=new Promise(r=>release=r);const png=await raster();
    const fetcher=async()=>{await gate;return new Response(png,{headers:{'content-type':'image/png'}});};
    const busy=Array.from({length:4},()=>privatePreviewMedia(preview,gateway,fetcher));
    try{assert.deepEqual(await privatePreviewMedia(preview,gateway,()=>{throw Error('must not fetch');}),plain);}
    finally{release();await Promise.all(busy);}
});
