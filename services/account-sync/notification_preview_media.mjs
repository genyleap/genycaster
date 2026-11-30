// Return only small, bounded raster bytes from the configured media gateway.
// No device-facing remote URL; no arbitrary origin or credentials.
import {previewAvatar} from './notification_delivery.mjs';
const limit=24*1024;
function dimensions(bytes,mime) {
    if(mime==='image/png'&&bytes.length>=33&&bytes.subarray(0,8).equals(Buffer.from([137,80,78,71,13,10,26,10]))&&
        bytes.readUInt32BE(8)===13&&bytes.toString('ascii',12,16)==='IHDR')
        return [bytes.readUInt32BE(16),bytes.readUInt32BE(20)];
    if(mime!=='image/jpeg'||bytes.length<4||bytes.readUInt16BE(0)!==0xffd8)return null;
    for(let i=2;i+4<=bytes.length;){
        if(bytes[i++]!==0xff)return null;
        while(i<bytes.length&&bytes[i]===0xff)i++;
        const marker=bytes[i++];
        if(marker===0xda||marker===0xd9||i+2>bytes.length)return null;
        const length=bytes.readUInt16BE(i);
        if(length<2||i+length>bytes.length)return null;
        if([0xc0,0xc1,0xc2].includes(marker)&&length>=8)
            return [bytes.readUInt16BE(i+5),bytes.readUInt16BE(i+3)];
        i+=length;
    }
    return null;
}
export async function privatePreviewMedia(preview,gateway,fetchImpl=fetch) {
    if(!preview)return null;
    const {avatar,...text}=preview;
    if(!previewAvatar(avatar))return text;
    try{
        const url=new URL('/v1/browser/images',gateway);
        url.searchParams.set('url',avatar);
        const response=await fetchImpl(url,{redirect:'error',signal:AbortSignal.timeout(1800),
            headers:{accept:'image/jpeg,image/png'}});
        if(!response.ok||!response.body)return text;
        const mime=response.headers.get('content-type')?.split(';')[0];
        if(!['image/jpeg','image/png'].includes(mime)||Number(response.headers.get('content-length'))>limit){
            await response.body.cancel();return text;
        }
        const reader=response.body.getReader(),chunks=[];let size=0;
        try{
            for(;;){const {done,value}=await reader.read();if(done)break;
                size+=value.byteLength;if(size>limit){await reader.cancel();return text;}
                chunks.push(Buffer.from(value));}
        }finally{reader.releaseLock();}
        const bytes=Buffer.concat(chunks),dim=dimensions(bytes,mime);
        if(!dim||dim.some(n=>n<1||n>256))return text;
        return {...text,avatar:{mime,data:bytes.toString('base64')}};
    }catch{return text;}
}
