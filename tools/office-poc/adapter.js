const surface = document.querySelector('#surface');
const status = document.querySelector('#status');
let mounted;
let busy = false;
const frames = () => new Promise(ok => requestAnimationFrame(() => requestAnimationFrame(ok)));

async function openDocument(file, engine, edit, saved) {
    mounted?.destroy();
    mounted = undefined;
    surface.replaceChildren();
    const format = file.name.split('.').pop().toLowerCase();
    if (!['docx', 'xlsx', 'pptx'].includes(format)) throw Error('Unsupported extension');
    const start = performance.now();
    let loaded;
    let client;
    if (engine === 'Silurus') {
        const library = await import('/silurus/' + format + '.mjs');
        loaded = performance.now();
        const target = format === 'xlsx' ? surface : surface.appendChild(document.createElement('canvas'));
        const Viewer = {docx: library.DocxViewer, pptx: library.PptxViewer, xlsx: library.XlsxViewer}[format];
        mounted = new Viewer(target);
        await mounted.load(await file.arrayBuffer());
    } else {
        if (!window.OfficeEngine) await new Promise((resolve, reject) => {
            const script = document.createElement('script');
            script.src = '/office/office-engine.embed.js';
            script.onload = resolve;
            script.onerror = () => reject(Error('Cannot load office-engine'));
            document.head.append(script);
        });
        loaded = performance.now();
        client = await new Promise((resolve, reject) => {
            mounted = OfficeEngine.mount(surface, {
                src: file, name: file.name, editable: edit, allowEdit: edit, allowSave: edit,
                fileMenu: false, allowOpen: false, allowDownload: edit && !saved,
                comments: false, onLoad: resolve, onError: reject, onSave: saved,
                style: {height: '100%'}
            });
        });
    }
    const ready = performance.now();
    await frames();
    return {client, startupMs: loaded-start, openMs: ready-loaded, frameMs: performance.now()-ready};
}
window.officeProbe = {openDocument, frames};
async function openSelected() {
    const file = document.querySelector('#file').files[0];
    if (!file || busy) return;
    busy = true;
    status.textContent = '여는 중…';
    document.querySelector('#nav').hidden = true;
    try {
        const result = await openDocument(file, document.querySelector('#engine').value, document.querySelector('#edit').checked);
        const previous = mounted.prevPage || mounted.prevSlide;
        const next = mounted.nextPage || mounted.nextSlide;
        if (previous && next) {
            document.querySelector('#nav').hidden = false;
            document.querySelector('#prev').onclick = () => previous.call(mounted);
            document.querySelector('#next').onclick = () => next.call(mounted);
        }
        status.textContent = file.name + ' · API 열기 ' + result.openMs.toFixed(1) + ' ms';
    } catch (error) { status.textContent = String(error); }
    finally { busy = false; }
}
document.querySelector('#file').onchange = openSelected;
document.querySelector('#reopen').onclick = openSelected;
