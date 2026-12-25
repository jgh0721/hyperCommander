// Engine-only read-only adapter. No Studio RPC, document mutation or export surface.
// The enclosing native owner must enforce a deadline and retire the renderer:
// synchronous WASM cannot be interrupted by a JavaScript timer.
export async function OpenReadOnly(Bridge, Engine, Canvas) {
    return OpenDocument(Bridge, Engine, () => Canvas, false);
}

// Paint page 0 first, then reserve every page with its size and correct the sizes in
// short slices. The returned controller owns the live model until disposed; later pages
// use a separate native render watchdog. Pages far from the view give their canvas back.
export async function OpenReadOnlyPages(Bridge, Engine, CreateCanvas, Options = {}) {
    if (typeof CreateCanvas !== 'function') throw new Error('canvas-factory');
    return OpenDocument(Bridge, Engine, CreateCanvas, true, Options);
}

async function OpenDocument(Bridge, Engine, CreateCanvas, AllPages, Options = {}) {
    const Trace=globalThis.__hcRhwpStartupTrace;
    if(Trace)Trace.end('js.moduleToAdapter',0);
    let Identity, Doc, Bytes, Cancelled = false, Retained = false, Disposed = false, Admitted = false, Dispose;
    let Initialized, Trapped = false;
    const Wakes=new Set();
    const Release=()=>{if(Disposed)return;Disposed=true;Bridge.CancelRequested.disconnect(Cancel);Options.signal?.removeEventListener('abort',Cancel);try{Doc?.free();}finally{Doc=undefined;Bytes=undefined;}};
    const Call = (Method, ...Args) => new Promise(Resolve => Bridge[Method](...Args, Resolve));
    const Report = (Type, Fields = {}) => Call('Report', JSON.stringify({...Identity, type:Type, ...Fields}));
    const Check = () => { if (Cancelled) throw new Error('cancelled'); };
    const Cancel = () => {
        Cancelled = true;
        for(const Wake of [...Wakes])Wake();
        if (Identity) void Report('CancelObserved');
        Dispose?.();
    };
    Bridge.CancelRequested.connect(Cancel);
    Options.signal?.addEventListener('abort',Cancel,{once:true});
    if(Options.signal?.aborted)Cancel();
    // The first layout and drawing in a new renderer compile most of the engine and look up the system
    // fonts. A page that is still waiting does that with a blank document of the engine itself.
    const Warm = () => {
        let Blank;
        try {
            Blank = Engine.HwpDocument.createEmpty?.();
            if (!Blank) return;
            Blank.createBlankDocument();
            Blank.insertText(0, 0, 0, '가나다 漢字 ABC 123');
            const Canvas = document.createElement('canvas');
            if (Blank.pageCount() > 0) Blank.renderPageToCanvas(0, Canvas, 1);
            Canvas.width = Canvas.height = 0;
        } catch (Error) {
            // The engine refused this call and is still usable; a trapped engine is not.
            if (Error instanceof WebAssembly.RuntimeError) Trapped = true;
        } finally { if (!Trapped) Blank?.free(); }
    };
    // The page can be loaded before a document exists. Connect before the first query so that
    // an input admitted in between is not missed; without the signal there is one query.
    const Pending = async () => {
        const Available = Bridge.OpenAvailable;
        if (!Available) return Call('PendingOpen');
        let Wake;
        const Admission = new Promise(Resolve => { Wake = () => Resolve(); });
        Available.connect(Wake); Wakes.add(Wake);
        try {
            const Meta = await Call('PendingOpen');
            if (Cancelled || Meta.version !== undefined) return Meta;
            if (await Promise.race([Initialized, Admission]) === true && !Cancelled) Warm();
            await Admission; Check();
            return await Call('PendingOpen');
        } finally { Available.disconnect(Wake); Wakes.delete(Wake); }
    };
    try {
        // Compile the trusted engine while the native side admits and supplies the input.
        // Observe failures even if the transfer is cancelled before the join.
        const InitStart=Trace?.begin();
        Initialized=Promise.resolve().then(()=>Engine.default()).then(()=>{
            Trace?.end('js.wasmInit',InitStart);
            return true;
        },()=>false);
        const Meta = await Pending();
        const TransferStart=Trace?.begin();
        Check();
        if (Meta.version !== 1 || Meta.readOnly !== true || !['hwp','hwpx'].includes(Meta.format)
            || !Number.isInteger(Meta.byteLength) || Meta.byteLength < 1
            || Meta.chunkSize !== 192 * 1024 || !/^[0-9a-f]{64}$/.test(Meta.sha256)) throw new Error('metadata');
        if(AllPages && Meta.renderMode!=='viewport-v1')throw new Error('render-mode');
        Identity = Object.fromEntries(['version','format','documentId','documentGeneration',
            'bindingOwner','bindingGeneration','epoch','operation'].map(Key => [Key, Meta[Key]]));
        Bytes = new Uint8Array(Meta.byteLength);
        for (let Offset = 0; Offset < Bytes.length; Offset += Meta.chunkSize) {
            const Text = atob(await Call('ReadChunk', Meta.operation, Offset));
            Check();
            if (Text.length !== Math.min(Meta.chunkSize, Bytes.length - Offset)) throw new Error('chunk');
            for (let Index = 0; Index < Text.length; ++Index) Bytes[Offset + Index] = Text.charCodeAt(Index);
        }
        Trace?.end('js.inputTransfer',TransferStart);
        const HashStart=Trace?.begin();
        const Digest = Array.from(new Uint8Array(await crypto.subtle.digest('SHA-256', Bytes)),
            Byte => Byte.toString(16).padStart(2, '0')).join('');
        Check();
        if (Digest !== Meta.sha256) throw new Error('hash');
        Trace?.end('js.inputHash',HashStart);
        if(!await Initialized||Trapped)throw new Error('wasm-init');
        Check();
        const ParseStart=Trace?.begin();
        Doc = new Engine.HwpDocument(Bytes);
        if (Doc.getSourceFormat() !== Meta.format) throw new Error('format');
        const Pages = Doc.pageCount();
        if (!Number.isInteger(Pages) || Pages < 1) throw new Error('pages');
        Trace?.end('js.parseLayout',ParseStart);
        const ParsedStart=Trace?.begin();
        if (!await Report('Parsed', {pageCount:Pages})) throw new Error('parsed-rejected');
        Check();
        Trace?.end('js.parsedAck',ParsedStart);
        const PreflightStart=Trace?.begin();
        const Sizes = [];
        // Validate the dimensions of a page before the engine allocates its canvas.
        const Measure = Page => {
            if (Sizes[Page]) return Sizes[Page];
            Check();
            const Info = JSON.parse(Doc.getPageInfo(Page));
            if (!Number.isFinite(Info.width) || !Number.isFinite(Info.height)
                || Info.width <= 0 || Info.height <= 0) throw new Error('page-budget');
            // RHWP reports dimensions rounded to 0.1 CSS px; its canvas uses
            // ceil(original dimension). Reserve the full rounding interval.
            return Sizes[Page] = {width:Math.ceil(Info.width + 0.05), height:Math.ceil(Info.height + 0.05)};
        };
        const FirstSize = Measure(0);
        Trace?.end('js.preflight',PreflightStart);
        const Frame=(FirstPaint=false)=>new Promise((Resolve,Reject)=>{
            let Handle;
            const Stop=()=>{if(Handle!==undefined)globalThis.cancelAnimationFrame?.(Handle);Wakes.delete(Stop);Reject(new Error('cancelled'));};
            Wakes.add(Stop);
            const Done=()=>{Wakes.delete(Stop);if(Cancelled)Reject(new Error('cancelled'));else Resolve();};
            Handle=requestAnimationFrame(()=>{
                if(Cancelled){Stop();return;}
                if(FirstPaint)Handle=requestAnimationFrame(Done);
                else Done();
            });
        });
        const ReserveStart=Trace?.begin();
        const Canvases=[];
        const Reserve=(Page,Size)=>{
            Check();const Canvas=CreateCanvas(Page,Pages,Size);
            if(!Canvas||!Canvas.isConnected)throw new Error('canvas');Canvases.push(Canvas);
        };
        Reserve(0,FirstSize);
        Trace?.end('js.reservePages',ReserveStart);
        const Paint=Page=>{
            Check();const Canvas=Canvases[Page];if(!Canvas.isConnected)throw new Error('canvas');
            const Size=Fit(Page);
            Doc.renderPageToCanvas(Page,Canvas,1);
            if(!Number.isInteger(Canvas.width)||!Number.isInteger(Canvas.height)||Canvas.width<1||Canvas.height<1
                ||Canvas.width>Size.width||Canvas.height>Size.height)throw new Error('canvas');
            Check();Options.onPaint?.(Page);return {width:Canvas.width,height:Canvas.height};
        };
        // Every page is reserved with the size of page 0 until its own size is known.
        const Fit=Page=>{
            const Known=!!Sizes[Page],Size=Measure(Page);
            if(!Known&&(Size.width!==FirstSize.width||Size.height!==FirstSize.height))Options.onSize?.(Page,Size);
            return Size;
        };
        const RenderStart=Trace?.begin();
        const First=Paint(0);
        Trace?.end('js.page0Render',RenderStart);
        const FrameStart=Trace?.begin();
        await Frame(true);
        Trace?.end('js.frameWait',FrameStart);
        Check();
        const AckStart=Trace?.begin();
        if (!await Report('FirstFrame', {page:0,...First})) throw new Error('frame-rejected');
        Trace?.end('js.firstFrameAck',AckStart);
        if(Trace)void Report('StartupTrace',{spans:Trace.finish()}).catch(()=>{});
        Admitted=true;Check();
        if(!AllPages)return {pageCount:Pages,renderedPages:1,printBytes:Bytes,...First};
        for(let Page=1;Page<Pages;++Page)Reserve(Page,FirstSize);
        Retained=true;
        const Painted=new Set([0]);let Queue=[],Wanted=[0],Measured=1,Busy=false,Timer,Paused=0,Sequence=0n,Safe,ResolveSafe;
        const Notify=()=>{if(!Cancelled)Options.onProgress?.(Painted.size,Pages);};
        const SafeEnd=()=>{ResolveSafe?.();ResolveSafe=undefined;Safe=undefined;};
        const Fail=async(Error,Page)=>{
            if(!Cancelled){Cancelled=true;Queue=[];for(const Wake of [...Wakes])Wake();
                try{await Report('ViewFailed');}finally{Options.onError?.(Error,Page);}}
        };
        // A4 at 96 dpi holds about 3.4 MiB per canvas. Keep the pages nearest to the view.
        const Keep=Options.keepPages??12;
        const Trim=()=>{
            const Low=Math.min(...Wanted),High=Math.max(...Wanted),Distance=Page=>Page<Low?Low-Page:Page>High?Page-High:0;
            for(const Page of [...Painted].sort((A,B)=>Distance(B)-Distance(A))){
                if(Painted.size<=Keep||!Distance(Page))return;
                const Canvas=Canvases[Page];Canvas.width=0;Canvas.height=0;Painted.delete(Page);Options.onRelease?.(Page);
            }
        };
        const MeasureSlice=()=>{
            const End=performance.now()+6;
            while(Measured<Pages&&performance.now()<End){
                try{Fit(Measured);}catch(Error){void Fail(Error,Measured).finally(()=>Release());return;}
                ++Measured;
            }
            Schedule();
        };
        const Pump=async()=>{
            Timer=undefined;if(Cancelled||Busy||Paused)return;
            if(!Queue.length){if(Measured<Pages)MeasureSlice();return;}
            const Page=Queue.shift();if(Painted.has(Page)){Schedule();return;}
            Busy=true;Safe=new Promise(Resolve=>{ResolveSafe=Resolve;});const Current=++Sequence;
            try {
                if(!await Report('ViewRenderBegin',{page:Page,sequence:Current.toString()}))throw new Error('render-begin-rejected');
                Check(); // A pending ACK can arrive after disposal; never re-enter WASM.
                const Size=Paint(Page);
                if(!await Report('ViewRenderEnd',{page:Page,sequence:Current.toString(),...Size}))throw new Error('render-end-rejected');
                Check();SafeEnd(); // Print may start now: no view WASM remains in flight.
                await Frame();Check();Painted.add(Page);Trim();Notify();
            }catch(Error){await Fail(Error,Page);}
            finally{SafeEnd();Busy=false;if(Cancelled)Release();else Schedule();}
        };
        const Schedule=()=>{if(!Cancelled&&!Busy&&!Paused&&(Queue.length||Measured<Pages)&&Timer===undefined)Timer=setTimeout(Pump,0);};
        Dispose=()=>{if(Cancelled&&Disposed)return;Cancelled=true;Queue=[];if(Timer!==undefined)clearTimeout(Timer);Timer=undefined;
            for(const Wake of [...Wakes])Wake();if(!Busy)Release();};
        Notify();Schedule();
        return {pageCount:Pages,...First,get renderedPages(){return Painted.size;},get disposed(){return Cancelled;},
            snapshotBytes(){Check();return Bytes.slice();}, // One retained source buffer; copy only for a print operation.
            requestPages(Indices){Check();if(!Array.isArray(Indices)||Indices.some(P=>!Number.isInteger(P)||P<0||P>=Pages))throw new Error('page-selection');
                if(Indices.length)Wanted=[...Indices];
                Queue=[...new Set(Indices)].filter(P=>!Painted.has(P));Schedule();},
            async pause(){Check();++Paused;await Safe;Check();},
            resume(){if(Cancelled)return;Paused=Math.max(0,Paused-1);Schedule();},dispose:Dispose};
    } catch (Error) {
        if (Identity && !Cancelled) await Report(AllPages&&Admitted?'ViewFailed':'Failed');
        Retained=false;
        throw Error;
    } finally {
        if(!Retained)Release();
    }
}
