import {ConnectEditor} from './editorAdapter.js';

const surface = document.querySelector('#document');
const status = document.querySelector('#status');
const call = (target, method, ...args) => new Promise(resolve => target[method](...args, resolve));
const nextFrame = () => new Promise(resolve => requestAnimationFrame(resolve));
const formats = new Set(['docx','xlsx','pptx']);

async function connect(channel) {
    const load = channel.objects.loadBridge;
    const editing = !!channel.objects.editBridge;
    let mounted, documentClient, snapshot, changed, action;
    let busy = false, enabled = false, disposed = false;
    // One synchronous edit can trigger the interceptor, input and dirty callbacks.
    // Publish the first change immediately, including before a same-turn save.
    let reported = false;
    function noteChange() {
        if (!changed || reported || disposed) return;
        reported = true;
        queueMicrotask(() => { reported = false; });
        changed();
    }
    function dispose() {
        disposed = true;
        mounted?.destroy();
    }
    window.addEventListener('pagehide', dispose, {once:true});
    load.CancelRequested.connect(dispose);

    // Native commands own save destinations. controller.save flushes in-progress edits first.
    async function exportBlob() {
        let blob;
        if (snapshot) throw Error('동시에 저장할 수 없습니다.');
        snapshot = value => { blob=value; };
        try {
            await mounted.controller.save();
            if (!(blob instanceof Blob)) throw Error('문서 내보내기에 실패했습니다.');
            return blob;
        } finally { snapshot = null; }
    }
    async function open(bytes,format) {
        if (disposed || !formats.has(format)) throw Error('지원하지 않는 문서입니다.');
        const file = new File([bytes],'document.'+format);
        documentClient = await new Promise((resolve,reject) => {
            mounted = OfficeEngine.mount(surface,{
                src:file, name:file.name, editable:editing, allowEdit:editing, allowSave:editing,
                allowOpen:false, allowDownload:false, fileMenu:false, comments:false,
                style:{height:'100%'},
                onLoad:resolve, onError:reject,
                onDirtyChange:dirty => { if (dirty) noteChange(); },
                onSave: blob => {
                    if (snapshot) snapshot(blob);
                    else void action?.('save');
                }
            });
        });
        if (documentClient.kind !== format || disposed) throw Error('문서 형식이 일치하지 않습니다.');
        if (editing) {
            // Track successive edits while the upstream dirty flag stays true.
            const writes = new Set([
                'docx.edit', 'docx.table', 'docx.image', 'docx.link', 'docx.style', 'docx.styleSet',
                'docx.page', 'docx.hf', 'comments.set', 'xlsx.set', 'xlsx.replace', 'xlsx.format',
                'xlsx.sheetOp', 'xlsx.bookOp', 'xlsx.import', 'xlsx.undo', 'xlsx.redo',
                'pptx.setText', 'pptx.shapes', 'pptx.slides', 'pptx.image', 'pptx.undo'
            ]);
            const previous = documentClient.interceptor;
            documentClient.interceptor = (method, args) => {
                if (writes.has(method)) noteChange();
                return previous?.(method, args);
            };
            surface.addEventListener('input', event => {
                if (event.target.isContentEditable || event.target.matches('textarea,input')) noteChange();
            });
        }
        const state=mounted.controller.snapshot();
        return {pageCount:Math.max(1,state.page?.count || state.outline?.items?.length || 1)};
    }
    async function firstFrame() {
        await nextFrame(); await nextFrame();
        const rect=surface.getBoundingClientRect();
        if (!surface.firstElementChild || disposed) throw Error('문서 화면을 생성하지 못했습니다.');
        status.hidden=true;
        return {width:Math.max(1,Math.round(rect.width)),height:Math.max(1,Math.round(rect.height))};
    }
    if (editing) {
        document.addEventListener('keydown', event => {
            if (!event.ctrlKey || event.altKey || event.isComposing || event.key.toLowerCase()!=='s') return;
            event.preventDefault(); event.stopImmediatePropagation();
            if (!busy) void action?.(event.shiftKey?'saveAs':'save');
        },true);
        await ConnectEditor(channel,{
            office:true,load:open,firstFrame,
            onChanged(fn) { changed=fn; },
            onAction(fn) { action=fn; },
            setEnabled(value) { enabled=value; surface.inert=busy || !enabled; },
            setSaving(value) { busy=value; surface.inert=busy || !enabled; },
            async flush() { document.activeElement?.blur(); await nextFrame(); },
            async export() {
                const blob=await exportBlob();
                return {bytes:new Uint8Array(await blob.arrayBuffer()),contentLoss:null};
            },
            saved() {}
        });
        return;
    }
    const meta=await call(load,'PendingOpen');
    const keys=['version','format','documentId','documentGeneration','bindingOwner','bindingGeneration','epoch','operation'];
    const identity=Object.fromEntries(keys.map(key=>[key,meta[key]]));
    const report=(type,fields={})=>call(load,'Report',JSON.stringify({...identity,type,...fields}));
    try {
        if (!formats.has(meta.format) || !meta.readOnly || !Number.isSafeInteger(meta.byteLength)
            || meta.byteLength<=0 || meta.byteLength>64*1024*1024 || meta.chunkSize!==192*1024) throw Error('문서 크기 또는 형식 오류');
        const bytes=new Uint8Array(meta.byteLength);
        for (let offset=0;offset<bytes.length;offset+=meta.chunkSize) {
            const encoded=await call(load,'ReadChunk',meta.operation,offset);
            const data=Uint8Array.fromBase64 ? Uint8Array.fromBase64(encoded) : atob(encoded);
            if (disposed || data.length!==Math.min(meta.chunkSize,bytes.length-offset)) throw Error('문서 전송 중단');
            if (typeof data==='string') {
                for (let i=0;i<data.length;i++) bytes[offset+i]=data.charCodeAt(i);
            } else bytes.set(data,offset);
        }
        const hash=Array.from(new Uint8Array(await crypto.subtle.digest('SHA-256',bytes)),v=>v.toString(16).padStart(2,'0')).join('');
        if (hash!==meta.sha256) throw Error('문서 무결성 확인 실패');
        if (!await report('Parsed',await open(bytes,meta.format))) throw Error('문서 열기 실패');
        if (!await report('FirstFrame',{page:0,...await firstFrame()})) throw Error('문서 표시 실패');
    } catch (error) { await report('Failed'); throw error; }
}

new QWebChannel(qt.webChannelTransport, channel => connect(channel).catch(error=>{
    status.hidden=false; status.textContent=String(error);
}));
