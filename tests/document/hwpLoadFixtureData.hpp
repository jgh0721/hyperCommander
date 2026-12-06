#pragma once
#include <QByteArray>
namespace hc::document::fixture
{
    inline const QByteArray Page("<!doctype html><canvas width='100' height='80'></canvas><script src='app.js'></script>");
    inline const QByteArray Script(R"JS(
new QWebChannel(qt.webChannelTransport, channel => {
    const bridge = channel.objects.loadBridge;
    bridge.PendingOpen(meta => {
        bridge.ReadChunk(meta.operation, 0, bytes => {
            if (!bytes) return;
            const identity = {...meta};
            for (const key of ['readOnly','byteLength','chunkSize','sha256','renderMode']) delete identity[key];
            bridge.Report(JSON.stringify({...identity,type:'Parsed',pageCount:1}), accepted => {
                if (!accepted) return;
                document.querySelector('canvas').getContext('2d').fillRect(0,0,100,80);
                requestAnimationFrame(() => requestAnimationFrame(() =>
                    bridge.Report(JSON.stringify({...identity,type:'FirstFrame',page:0,width:100,height:80}))));
            });
        });
    });
});
)JS");
    inline QByteArray DeferredScript(bool Hang)
    {
        auto Result=Script;
        Result.replace("pageCount:1", "pageCount:3");
        Result.replace("bridge.Report(JSON.stringify({...identity,type:'FirstFrame',page:0,width:100,height:80}))",
            "bridge.Report(JSON.stringify({...identity,type:'FirstFrame',page:0,width:100,height:80}), ok => { if(ok)setTimeout(()=>{bridge.Report(JSON.stringify({...identity,type:'ViewRenderBegin',page:1,sequence:'1'}), accepted=>{if(!accepted)return;" +
            QByteArray(Hang?"document.title='deferred-running';while(true){}":"bridge.Report(JSON.stringify({...identity,type:'ViewFailed'}));") + "});},600);})");
        return Result;
    }
    // Official @rhwp/core 0.9.1 npm assets, gitHead 981ce66b4183b13c1a3b5907e04a8969c8c42034.
    // Test-only pins; package integrity receipt is tools/rhwp/engine-lock.json.
    inline const QByteArray EngineJsSha("75eaf7070854c66d31b2223558a4128d05d00dff46b51051ec943cfe250c6365");
    inline const QByteArray EngineWasmSha("e2e56dfd387ffee5b0995d23e4a0086001407f12a045820eb61bd6a506c9abc1");
    // Local adapter updated by 34539d6 (tabbed HWP viewer); upstream engine pins stay unchanged.
    inline const QByteArray AdapterSha("ebf883b5f6ac9d40c2ee43803cda8adc70cc0499cc538470be17b7f10043214a");
    inline const QByteArray EnginePage("<!doctype html><script type='module' src='app.js'></script>");
    inline const QByteArray EngineScript(R"JS(
import * as Engine from './rhwp.js';
import {OpenReadOnlyPages} from './adapter.js';
new QWebChannel(qt.webChannelTransport, channel => {
    OpenReadOnlyPages(channel.objects.loadBridge, Engine, () => {
        const canvas = document.createElement('canvas'); document.body.append(canvas); return canvas;
    })
        .then(() => { document.title = 'rendered'; })
        .catch(error => { document.title = 'failed:' + String(error); });
});
)JS");
}
