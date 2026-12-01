// Persistent browser-owned text inputs. The overlay is a sibling of the Qt
// canvas, never inside Qt's touch-action:none window. No gesture synthesizing.
(() => {
    const fields=new Map();
    let layer=null,refreshFrame=0;
    const registeredFonts=new Map();
    function registerFont(family,bytes,weight){
        const key=family+":"+weight;
        if(registeredFonts.has(key)||typeof FontFace!=="function")return;
        const face=new FontFace(family,bytes,{weight:String(weight)});
        registeredFonts.set(key,face);
        document.fonts.add(face);
        face.load().then(refresh,()=>{document.fonts.delete(face);registeredFonts.delete(key);});
    }
    function fontStack(family){
        if(!family||/^sans serif$|^sans-serif$|^system-ui$/i.test(family))
            return '"DejaVu Sans", sans-serif';
        if(/^monospace$/i.test(family))return '"DejaVu Sans Mono", monospace';
        return '"'+String(family).replace(/["\\]/g,"")+'", "DejaVu Sans", sans-serif';
    }
    function canvasRect(screen){
        // Qt's canvas can be offset within its host on WebKit (safe areas,
        // visual viewport panning and decorated QQuickWindows).
        const shadow=screen.querySelector("#qt-shadow-container")?.shadowRoot;
        const nodes=[...(shadow||screen).querySelectorAll(".qt-window-canvas")];
        const boxes=nodes.map(n=>n.getBoundingClientRect()).filter(b=>b.width>0&&b.height>0);
        return boxes.sort((a,b)=>b.width*b.height-a.width*a.height)[0]||screen.getBoundingClientRect();
    }
    function host(){
        const screen=document.getElementById('qt-screen');
        if(!screen)return null;
        if(!layer){
            layer=document.createElement('div');
            layer.id='genycaster-native-input-layer';
            layer.style.cssText='position:absolute;inset:0;z-index:2;pointer-events:none;touch-action:auto;overflow:visible;';
            screen.after(layer);
            const style=document.createElement('style');
            style.textContent='.genycaster-native-input::placeholder{color:var(--placeholder);opacity:1}';
            layer.append(style);
        }
        return screen;
    }
    function remove(field){
        fields.delete(field.token);
        field.input.style.pointerEvents='none';
        const wasFocused=document.activeElement===field.input;
        if(wasFocused)field.input.blur();
        if(field.input instanceof HTMLInputElement||field.input instanceof HTMLTextAreaElement)field.input.value='';
        else field.input.textContent='';
        field.input.remove();
        if(wasFocused||field.wasFocused)window.dispatchEvent(new Event('genycaster-editor-released'));
    }
    function paint(f){
        const active=document.activeElement===f.input;
        const ink=(active||f.options.paintIdle)?f.options.ink:'transparent';
        const placeholder=(active||f.options.paintIdle)?(f.options.placeholderInk||'#999999'):'transparent';
        for(const [key,value] of Object.entries({color:ink,webkitTextFillColor:ink})){
            if(f.style[key]!==value){f.input.style[key]=value;f.style[key]=value;}
        }
        if(f.style.placeholderInk!==placeholder){
            f.input.style.setProperty('--placeholder',placeholder);
            f.style.placeholderInk=placeholder;
        }
    }
    function revealScrollEnd(f){
        const i=f.input;
        if(f.options.ownsScroll&&f.followTail&&i===document.activeElement&&!f.composing
            &&i.selectionStart===i.selectionEnd&&i.selectionEnd===i.value.length)
            i.scrollTop=i.scrollHeight;
    }
    function layout(f){
        const screen=host(),g=f.options.geometry;
        if(!screen||!g||!g.windowWidth||!g.windowHeight||g.clipWidth<=0||g.clipHeight<=0)return false;
        const b=canvasRect(screen),origin=layer.getBoundingClientRect();
        const sx=b.width/g.windowWidth,sy=b.height/g.windowHeight;
        if(!Number.isFinite(sx)||!Number.isFinite(sy)||sx<=0||sy<=0)return false;
        const o=f.options;
        const previousScroll=f.input.scrollTop;
        const x=g.x+(o.leftPadding||0),y=g.y+(o.topPadding||0);
        const w=g.width-(o.leftPadding||0)-(o.rightPadding||0),h=g.height-(o.topPadding||0)-(o.bottomPadding||0);
        const left=Math.max(0,g.clipX-x)*sx,top=Math.max(0,g.clipY-y)*sy;
        const right=Math.max(0,x+w-g.clipX-g.clipWidth)*sx,bottom=Math.max(0,y+h-g.clipY-g.clipHeight)*sy;
        if(w*sx<=left+right||h*sy<=top+bottom)return false;
        // Keep the CSS input at the iOS non-auto-zoom threshold, then scale
        // its entire box back to the exact QML font and content geometry.
        const size=Math.max(1,(o.fontSize||16)*sx);
        const scale=Math.min(1,size/16);
        const style={left:(b.left-origin.left+x*sx)+'px',top:(b.top-origin.top+y*sy)+'px',
            width:w*sx/scale+'px',height:h*sy/scale+'px',
            transform:scale===1?'none':'scale('+scale+')',transformOrigin:'top left',
            clipPath:left||top||right||bottom?'inset('+top/scale+'px '+right/scale+'px '+bottom/scale+'px '+left/scale+'px)':'none',
            fontFamily:fontStack(o.fontFamily),fontSize:size/scale+'px',
            fontWeight:String(o.fontWeight||400),caretColor:o.accent,
            lineHeight:o.lineHeight?String(o.lineHeight):'normal',
            textAlign:o.rtl?'right':'left'};
        for(const [key,value] of Object.entries(style)){
            if(f.style[key]!==value){f.input.style[key]=value;f.style[key]=value;}
        }
        const i=f.input;
        const viewportSize=style.width+":"+style.height;
        const resized=f.viewportSize!==viewportSize;
        f.viewportSize=viewportSize;
        if(i.dir!==(o.rtl?'rtl':'ltr'))i.dir=o.rtl?'rtl':'ltr';
        if(i.placeholder!==(o.placeholder||''))i.placeholder=o.placeholder||'';
        if(i.tagName==='INPUT'&&i.type!==(o.masked?'password':'text'))i.type=o.masked?'password':'text';
        paint(f);
        if(i.readOnly!==!!o.readOnly)i.readOnly=!!o.readOnly;
        const limit=Math.max(1,Math.min(262144,Number(o.maxLength)||262144));
        if(i.maxLength!==limit)i.maxLength=limit;
        if(resized&&o.ownsScroll){
            if(f.followTail)revealScrollEnd(f);
            else i.scrollTop=previousScroll;
        }
        return true;
    }
    function open(token,value,options,reply,selectionReply){
        if(!isSecureContext||!host()||typeof token!=='string'||!token.length||token.length>128||
            typeof value!=='string'||value.length>262144||typeof reply!=='function')return false;
        if(fields.has(token))return sync(token,value,options);
        const multiline=!!options.multiline&&!options.masked;
        // Never mount a browser editor for a read-only surface.
        if(options.readOnly || options.readOnlyCast)return false;
        const input=document.createElement(multiline?'textarea':'input');
        if(!multiline)input.type=options.masked?'password':'text';
        input.className='genycaster-native-input';
        input.autocomplete='off';input.spellcheck=!options.sensitive;
        input.setAttribute('autocapitalize',options.sensitive?'none':'sentences');
        input.setAttribute('autocorrect',options.sensitive?'off':'on');
        input.setAttribute('aria-label',options.placeholder||'Text input');
        input.style.cssText='position:absolute;pointer-events:auto;touch-action:auto;user-select:text;-webkit-user-select:text;-webkit-touch-callout:default;box-sizing:border-box;border:0;outline:0;margin:0;padding:0;background:transparent;resize:none;appearance:none;-webkit-appearance:none;line-height:1.25;-webkit-text-size-adjust:100%;text-size-adjust:100%;';
        if(multiline&&options.ownsScroll){
            input.style.overflowY='auto';
            input.style.overflowX='hidden';
            input.style.overscrollBehavior='contain';
            input.style.webkitOverflowScrolling='touch';
        }
        input.value=value;value='';
        const f={token,input,options,reply,selectionReply,style:Object.create(null),composing:false,focusEpoch:0,wasFocused:false,followTail:false};
        fields.set(token,f);layer.append(input);
        if(!layout(f)){remove(f);return false;}
        const selection=()=>{if(fields.get(token)===f&&!f.composing)selectionReply?.(token,input.selectionStart||0,input.selectionEnd||0);};
        const publish=()=>{if(fields.get(token)===f&&!f.composing){
            f.followTail=true;
            reply(token,input.value,true);selection();
            revealScrollEnd(f);
        }};
        input.addEventListener('focus',()=>{
            if(fields.get(token)!==f)return;
            f.wasFocused=true;
            paint(f);
            selectionReply?.(token,-1,1);
        });
        input.addEventListener('blur',()=>{
            if(fields.get(token)!==f)return;
            paint(f);
            selectionReply?.(token,-1,0);
        });
        input.addEventListener('select',selection);
        input.addEventListener('selectionchange',selection);
        input.addEventListener('click',()=>{
            // A tap selects a new insertion point. A pan does not emit click.
            f.followTail=input.selectionStart===input.selectionEnd&&input.selectionEnd===input.value.length;
            selection();
        });
        input.addEventListener('keyup',e=>{
            if(['ArrowUp','ArrowDown','ArrowLeft','ArrowRight','End','Home','PageUp','PageDown'].includes(e.key))
                f.followTail=true;
            selection();
        });
        if(options.ownsScroll){
            // User-driven scrolling takes precedence over automatic caret
            // following, including while Qt is still settling its layout.
            const stopFollowing=()=>{f.followTail=false;};
            input.addEventListener('wheel',stopFollowing,{passive:true});
            input.addEventListener('pointerdown',stopFollowing,{passive:true});
            input.addEventListener('touchmove',stopFollowing,{passive:true});
        }
        input.addEventListener('compositionstart',()=>{f.composing=true;});
        input.addEventListener('compositionend',()=>{f.composing=false;publish();});
        input.addEventListener('input',publish);
        input.addEventListener('keydown',e=>{
            if(e.key==='Enter'&&!multiline&&!f.composing){e.preventDefault();selectionReply?.(token,-2,0);}
        });
        if(options.sensitive){
            input.setAttribute('data-lpignore','true');input.setAttribute('data-1p-ignore','true');
            input.addEventListener('copy',e=>e.preventDefault());
            input.addEventListener('cut',e=>e.preventDefault());
            input.addEventListener('paste',e=>{
                const raw=e.clipboardData?.getData('text/plain');
                if(typeof raw!=='string')return;
                e.preventDefault();
                const start=input.selectionStart,end=input.selectionEnd;
                const limit=Math.max(0,input.maxLength-(input.value.length-(end-start)));
                input.setRangeText(raw.replace(/\s+/g,' ').slice(0,limit),start,end,'end');publish();
            });
        }
        // Native default actions are never prevented for ordinary text.
        for(const name of ['keydown','keyup','keypress','paste','copy','cut','beforeinput','input','compositionstart','compositionupdate','compositionend','contextmenu','pointerdown','pointerup','touchstart','touchmove','touchend'])
            input.addEventListener(name,e=>e.stopPropagation());
        return true;
    }
    function sync(token,value,options){
        const f=fields.get(token);if(!f)return false;
        if(options.readOnly||options.readOnlyCast){remove(f);return false;}
        f.options=options;
        if(!layout(f)){remove(f);return false;}
        if(!options.geometryOnly&&!f.composing&&f.input.value!==value){
            const start=f.input.selectionStart,end=f.input.selectionEnd;
            const scroll=f.input.scrollTop;
            f.input.value=value;
            f.input.setSelectionRange(Math.min(start,value.length),Math.min(end,value.length));
            if(options.ownsScroll)f.input.scrollTop=scroll;
        }
        if(options.focusRequested){
            f.followTail=true;
            ++f.focusEpoch;
            if(Number.isInteger(options.start)&&Number.isInteger(options.end)&&!f.composing)
                f.input.setSelectionRange(Math.max(0,Math.min(options.start,f.input.value.length)),
                    Math.max(0,Math.min(options.end,f.input.value.length)));
            if(document.activeElement!==f.input)f.input.focus({preventScroll:true});
            revealScrollEnd(f);
        }
        return true;
    }
    function refresh(){
        if(refreshFrame)return;
        refreshFrame=requestAnimationFrame(()=>{
            refreshFrame=0;
            for(const f of [...fields.values()])if(!layout(f)){remove(f);f.reply(f.token,'',false);}
        });
    }
    // Outside taps belong entirely to Qt. Canceling pointerdown suppresses
    // compatibility mouse events on touch WebKit and can swallow Cancel,
    // Publish or toolbar actions. Let native focus/default actions run.
    // The shell independently holds canvas geometry until the gesture ends.
    let outsidePointer=null;
    document.addEventListener('pointerdown',event=>{
        const active=document.activeElement;
        if(!active?.classList.contains('genycaster-native-input'))return;
        if(event.composedPath().includes(active))return;
        if(event.composedPath().includes(document.getElementById('qt-screen'))){
            const field=[...fields.values()].find(f=>f.input===active);
            if(field)outsidePointer={id:event.pointerId,field,focusEpoch:field.focusEpoch};
        }
    },{capture:true,passive:true});
    function finishOutside(event){
        if(!outsidePointer||outsidePointer.id!==event.pointerId)return;
        const {field,focusEpoch}=outsidePointer;outsidePointer=null;
        // No synthetic click or preventDefault. Release the old field unless
        // the Qt action explicitly restored its focus (e.g. choosing a mention).
        requestAnimationFrame(()=>{
            if(fields.get(field.token)===field&&field.focusEpoch===focusEpoch
                &&document.activeElement===field.input)field.input.blur();
        });
    }
    document.addEventListener('pointerup',finishOutside,{capture:true,passive:true});
    document.addEventListener('pointercancel',finishOutside,{capture:true,passive:true});
    window.addEventListener('blur',()=>{outsidePointer=null;});
    window.addEventListener('resize',refresh);
    window.visualViewport?.addEventListener('resize',refresh);
    window.visualViewport?.addEventListener('scroll',refresh);
    window.addEventListener('pagehide',()=>{for(const f of [...fields.values()])remove(f);});
    window.__genycasterSystemEditor=Object.freeze({open,sync,refresh,registerFont,cancel(token){const f=fields.get(token);if(f)remove(f);}});
})();
