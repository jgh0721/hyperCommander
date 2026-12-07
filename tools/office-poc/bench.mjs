import { chromium } from 'playwright-core';
import { PNG } from 'pngjs';
import { mkdir, readFile, writeFile } from 'node:fs/promises';
import path from 'node:path';
import { serve } from './server.mjs';

const [inputs, results, count = '5'] = process.argv.slice(2);
if (!inputs || !results || !Number.isInteger(+count) || +count < 1) throw Error('Usage: node bench.mjs fixtures output [runs]');
await mkdir(results, {recursive: true});
const server = await serve();
let browser;
const rows = [];
function marker(buffer) {
    const {width, height, data} = PNG.sync.read(buffer);
    let pixels = 0, x, y;
    for (let row = 0; row < height; row++) {
        for (let col = 0; col < width; col++) {
            const index = (width * row + col) * 4;
            if (data[index] !== 39 || data[index+1] !== 182 || data[index+2] !== 122) continue;
            if (!pixels) { x = col; y = row; }
            pixels++;
        }
    }
    return {pixels, x, y};
}
try {
    browser = await chromium.launch({executablePath: process.env.EDGE_PATH ||
        'C:/Program Files (x86)/Microsoft/Edge/Application/msedge.exe', headless: true});
    for (let run = 1; run <= Number(count); run++) {
        for (const format of ['docx','xlsx','pptx']) {
            for (const engine of (run % 2 ? ['Silurus','office-view','office-engine'] : ['office-engine','office-view','Silurus'])) {
                const ctx = await browser.newContext({viewport:{width:1280,height:800}, deviceScaleFactor:1});
                const page = await ctx.newPage();
                page.setDefaultTimeout(6000);
                const row = {run,format,engine,browser:browser.version()};
                rows.push(row);
                try {
                    await page.goto('http://127.0.0.1:' + server.address().port);
                    const bytes = await readFile(path.join(inputs, 'sample.'+format));
                    await page.evaluate(({b,format}) => {
                        window.input = new File([Uint8Array.from(atob(b), c=>c.charCodeAt(0))], 'sample.'+format);
                    }, {b:bytes.toString('base64'), format});
                    await page.evaluate(engine => {
                        window.started = performance.now();
                        window.ready = officeProbe.openDocument(input, engine === 'office-view' ? 'office-engine' : engine, engine === 'office-engine',
                            blob => {window.exported = blob;}).then(({client,...metrics}) => {
                                window.client = client;
                                window.metrics = metrics;
                            }).catch(e => {window.openError = String(e);});
                    }, engine);
                    let shot, mark;
                    const deadline = Date.now() + 10000;
                    do {
                        shot = await page.screenshot();
                        mark = marker(shot);
                        if (mark.pixels >= 50) {
                            row.markerUpperMs = await page.evaluate(() => performance.now()-started);
                            break;
                        }
                        if (await page.evaluate(()=>window.openError)) break;
                    } while (Date.now() < deadline);
                    row.markerPixels = mark.pixels;

                    await page.waitForFunction(()=>window.metrics || window.openError);
                    const error = await page.evaluate(()=>window.openError);
                    if (error) throw Error(error);
                    Object.assign(row, await page.evaluate(()=>window.metrics));
                    if (run === 1) await page.screenshot({path:path.join(results,engine+'-'+format+'.png')});
                    await page.evaluate(() => {
                        window.events = {};
                        for (const name of ['pointerdown','keydown']) {
                            document.addEventListener(name, e=>{
                                const start = e.timeStamp;
                                officeProbe.frames().then(()=>events[name] = performance.now()-start);
                            },{capture:true,once:true});
                        }
                    });
                    await page.mouse.click(Math.min(1250,(mark.x ?? 450)+3), Math.min(780,(mark.y ?? 350)+3));
                    await page.keyboard.press('ArrowRight');
                    await page.waitForFunction(()=>events.keydown && events.pointerdown);
                    Object.assign(row, await page.evaluate(()=>events));
                    if (engine === 'office-engine') {
                        if (format === 'docx') {
                            const editor = page.locator('[contenteditable=true]').first();
                            await editor.click();
                            const start = performance.now();
                            await page.keyboard.insertText('HC-EDIT');
                            await page.waitForFunction(()=>document.querySelector('#surface').innerText.includes('HC-EDIT'));
                            row.editMs = performance.now()-start;
                        } else {
                            row.editMs = await page.evaluate(async format=>{
                                const start = performance.now();
                                if (format === 'xlsx') await client.call('xlsx.set',0,[{r:0,c:1,input:'HC-EDIT'}]);
                                else {
                                    const slide = await client.call('pptx.slide',0);
                                    const shape = slide.els.find(el => el.t === 'shape' && el.top !== undefined);
                                    if (!shape) throw Error('Expected marker shape');
                                    await client.call('pptx.shapes',0,[{op:'fill',top:shape.top,color:'#CC4433'}]);
                                }
                                return performance.now()-start;
                            }, format);
                        }
                        const saved = await page.evaluate(async ()=>{
                            const start = performance.now();
                            const blob = await client.call('save');
                            const saveMs = performance.now()-start;
                            return {saveMs, bytes:Array.from(new Uint8Array(await blob.arrayBuffer()))};
                        });
                        row.saveMs = saved.saveMs;
                        await writeFile(path.join(results, 'saved-'+run+'.'+format), Buffer.from(saved.bytes));
                    }
                } catch (e) { row.error = String(e).slice(0,500); }
                finally { await ctx.close(); }
                console.log(run,engine,format,row.error || 'ok');
                await writeFile(path.join(results,'samples.json'), JSON.stringify(rows,null,2));
            }
        }
    }
} finally {
    await browser?.close();
    server.close();
}
if (rows.some(row=>row.error || !row.markerUpperMs)) process.exitCode=1;
