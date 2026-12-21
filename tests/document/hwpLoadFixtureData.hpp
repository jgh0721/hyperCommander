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
    // Official @rhwp/core 0.9.3 npm assets, gitHead d29161a12171a8dab4982089752b25414fd2bd4f.
    // Test-only pins; package integrity receipt is tools/rhwp/engine-lock.json.
    inline const QByteArray EngineJsSha("bd1c9d50a37eafa33b62b3cd732cdab27539e7c512d591611d3ee369ed11a90e");
    inline const QByteArray EngineWasmSha("f4540b6d5de9fbcf47174ff0ff80dd104e671848c1f71ed32dd2a10c3d22f003");
    // Local adapter updated by c89af026 (comic preview follows the cursor); upstream engine pins stay unchanged.
    inline const QByteArray AdapterSha("a2a08463dbe7b90cebe09753868aa88f03aa1c2c182515f84bd65120f8174586");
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
