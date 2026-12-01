// Return only bounded, re-encoded raster bytes from the configured gateway.
// The device never receives a remote image URL or an arbitrary network target.
import sharp from 'sharp';
import {previewAvatar} from './notification_delivery.mjs';
const inputLimit=2*1024*1024, outputLimit=24*1024;
const formats=new Map([['image/jpeg','jpeg'],['image/png','png'],['image/webp','webp'],['image/avif','heif'],['image/gif','gif']]);
let active=0;
export async function privatePreviewMedia(preview,gateway,fetchImpl=fetch) {
    if(!preview)return null;
    const {avatar,...text}=preview;
    if(!previewAvatar(avatar)||active>=4)return text;
    active++;
    try {
        const url=new URL('/v1/browser/images',gateway);
        url.searchParams.set('url',avatar);
        const response=await fetchImpl(url,{redirect:'error',signal:AbortSignal.timeout(2200),
            headers:{accept:'image/webp,image/png,image/jpeg,image/gif'}});
        if(!response.ok||!response.body)return text;
        const mime=response.headers.get('content-type')?.split(';')[0];
        if(!formats.has(mime)||Number(response.headers.get('content-length'))>inputLimit){
            await response.body.cancel();return text;
        }
        const reader=response.body.getReader(),chunks=[];let size=0;
        try {
            for(;;){const {done,value}=await reader.read();if(done)break;
                size+=value.byteLength;if(size>inputLimit){await reader.cancel();return text;}
                chunks.push(Buffer.from(value));}
        }finally{reader.releaseLock();}
        // Decode only the first frame, cap source pixels, strip metadata,
        // normalize orientation and dimensions; never preserve upstream bytes.
        const input=sharp(Buffer.concat(chunks),{limitInputPixels:4194304,failOn:'error',pages:1});
        const meta=await input.metadata();
        if(meta.format!==formats.get(mime)||!meta.width||!meta.height||
            meta.width*meta.height>4194304)return text;
        const bytes=await input.rotate().resize(128,128,{fit:'cover',position:'centre'})
            .flatten({background:'#e5e7eb'}).jpeg({quality:78,mozjpeg:true}).timeout({seconds:1}).toBuffer();
        if(!bytes.length||bytes.length>outputLimit)return text;
        return {...text,avatar:{mime:'image/jpeg',data:bytes.toString('base64')}};
    }catch{return text;}
    finally{active--;}
}
