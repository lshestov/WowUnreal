import { createReadStream } from 'node:fs';
import { readFile } from 'node:fs/promises';
import { join } from 'node:path';
import { createInterface } from 'node:readline';

const phase = 'initial-abbey';
const timerColumns = 'ThreadName,TimerName,StartTime,EndTime,Duration,Depth';
const gameTimer = /^GameThread,(?:"((?:[^"]|"")*)"|([^,]*)),([^,]+),([^,]+),[^,]+,(\d+)$/;

function requireEvidence(condition, explanation) {
    if (!condition) throw new Error(explanation);
}

function roundMs(value) {
    return Number(value.toFixed(3));
}

async function readStartupTimers(path) {
    const stream = createReadStream(path, { encoding: 'utf8' });
    const rows = createInterface({ input: stream, crlfDelay: Infinity });
    const stack = [];
    const calls = [];
    let setup, firstTick, rigVM, engineInit;
    let header = true;
    let previousStart = 0;
    try {
        for await (const line of rows) {
            if (header) {
                requireEvidence(line.replace(/^\uFEFF/, '') === timerColumns, 'Unexpected Insights CSV columns');
                header = false;
                continue;
            }
            if (!line.startsWith('GameThread,')) continue;
            const fields = gameTimer.exec(line);
            requireEvidence(fields, 'Invalid GameThread timer row');
            const [, quotedName, rawName, startText, endText, depthText] = fields;
            const name = rawName ?? quotedName.replaceAll('""', '"');
            const start = Number(startText);
            const end = Number(endText);
            const depth = Number(depthText);
            requireEvidence(Number.isFinite(start) && Number.isFinite(end) && end >= start && start >= previousStart,
                'GameThread timers must be valid and ordered by start time');
            previousStart = start;

            if (firstTick && calls.some(draw => draw.start >= setup.end && draw.submitted && draw.drawingEnded)
                && start > firstTick.end) break;

            stack.length = depth;
            const event = { name, start, end, parents: stack.map(parent => parent.name) };
            stack.push(event);
            switch (name) {
                case 'FEngineLoop::Init': engineInit ??= event; break;
                case 'WowPerformanceSetup': setup ??= event; break;
                case 'FEngineLoop::Tick':
                    if (setup) firstTick ??= event;
                    break;
                case 'FRigVMRegistry::RefreshEngineTypes':
                    if (setup) rigVM ??= event;
                    break;
                case 'FViewport_Draw': calls.push(event); break;
                case 'BeginRenderingViewFamily':
                case 'EndDrawingCommand': {
                    const viewport = stack.findLast(parent => parent.name === 'FViewport_Draw');
                    if (viewport && end <= viewport.end) {
                        if (name === 'BeginRenderingViewFamily') viewport.submitted ??= event;
                        else if (viewport.submitted && start >= viewport.submitted.start) viewport.drawingEnded ??= event;
                    }
                    break;
                }
                default: break;
            }
        }
    } finally {
        stream.destroy();
        rows.close();
    }

    const firstCall = calls[0];
    const isSceneDraw = draw => draw.submitted && draw.drawingEnded;
    const firstScene = calls.find(isSceneDraw);
    const firstSceneAfterSetup = calls.find(draw => draw.start >= setup?.end && isSceneDraw(draw));
    requireEvidence(engineInit && setup && firstTick && firstCall && firstSceneAfterSetup,
        'Trace must include engine initialization, route setup, first tick and a complete viewport scene draw');

    function relative(event) {
        return {
            timer: event.name,
            traceStartSeconds: event.start,
            startSinceSetupMs: roundMs((event.start - setup.start) * 1000),
            endSinceSetupMs: roundMs((event.end - setup.start) * 1000),
            durationMs: roundMs((event.end - event.start) * 1000),
            parents: event.parents,
        };
    }
    function describeDraw(draw) {
        return {
            ...relative(draw),
            sceneSubmitSinceSetupMs: draw.submitted ? relative(draw.submitted).startSinceSetupMs : null,
            endDrawingCommandSinceSetupMs: draw.drawingEnded ? relative(draw.drawingEnded).endSinceSetupMs : null,
        };
    }
    return {
        engineInitialization: relative(engineInit),
        routeSetup: relative(setup),
        firstViewportCall: describeDraw(firstCall),
        firstSceneDraw: describeDraw(firstScene),
        firstSceneDrawAfterRouteSetup: describeDraw(firstSceneAfterSetup),
        viewportCallsBeforeFirstSceneDraw: calls.slice(0, calls.indexOf(firstScene)).map(describeDraw),
        firstEngineTick: relative(firstTick),
        rigVMRefreshAfterSetup: rigVM ? relative(rigVM) : null,
    };
}

function logTime(line) {
    const stamp = /^\[(\d{4})\.(\d{2})\.(\d{2})-(\d{2})\.(\d{2})\.(\d{2}):(\d{3})\]/.exec(line);
    requireEvidence(stamp, `Missing Unreal log timestamp for ${line}`);
    const [year, month, day, hours, minutes, seconds, milliseconds] = stamp.slice(1).map(Number);
    return Date.UTC(year, month - 1, day, hours, minutes, seconds, milliseconds);
}

function streamingFromLog(log, frame) {
    requireEvidence(!/Authenticating with|Connecting to auth|Entering world as|Fatal error:|Assertion failed:|Failed to compile Material|invalid shader ?map|will use default material/i.test(log),
        'Unexpected network login, fatal or shader error in client.log');
    const rows = log.split(/\r?\n/);
    const queueLines = rows.filter(line => line.includes('LogWowWorld: Initial load: 25 tiles queued, 0 already loaded, 25 total tracked'));
    const samples = rows.filter(line => line.includes(`WorldPerformance sample phase=${phase} engineFrame=${frame.engineFrame} `));
    const settled = rows.filter(line => line.includes(`WorldPerformance settled=${phase} `));
    const expectedTile = /LogWowWorld: Initial tile (\d+,\d+) loaded \((\d+)\/25\)/;
    const tiles = rows.filter(line => expectedTile.test(line));
    requireEvidence(queueLines.length === 1 && samples.length === 1 && settled.length === 1 && tiles.length === 25,
        'Expected one Abbey setup, first frame log, settled marker and all 25 initial tiles');

    const coordinates = new Set();
    const queueTime = logTime(queueLines[0]);
    const sampleTime = logTime(samples[0]);
    requireEvidence(sampleTime >= queueTime, 'First sample predates the queue log');
    let previousTime = queueTime;
    for (const [index, line] of tiles.entries()) {
        const [, coordinate, progress] = expectedTile.exec(line);
        const time = logTime(line);
        requireEvidence(Number(progress) === index + 1 && !coordinates.has(coordinate) && time >= previousTime,
            'Initial tile progress is duplicated or out of order');
        coordinates.add(coordinate);
        previousTime = time;
    }
    requireEvidence(logTime(settled[0]) >= previousTime, 'Settled marker predates the last tile log');
    return {
        initialTilesQueued: 25,
        initialTilesLoaded: coordinates.size,
        queueToFirstTileMs: logTime(tiles[0]) - queueTime,
        queueToLastTileMs: previousTime - queueTime,
        firstSampleToFirstTileMs: logTime(tiles[0]) - sampleTime,
        queueToOfflineSettledMilestoneMs: logTime(settled[0]) - queueTime,
        settledIncludesRouteDurationAndOtherReadinessChecks: true,
    };
}

async function main(directory) {
    requireEvidence(directory, 'Usage: node Measure-FirstViewport.mjs <trace-output-directory>');
    const [timers, frameCsv, clientLog, runtime] = await Promise.all([
        readStartupTimers(join(directory, 'events.csv')),
        readFile(join(directory, 'frames.csv'), 'utf8'),
        readFile(join(directory, 'client.log'), 'utf8'),
        readFile(join(directory, 'runtime.json'), 'utf8').then(json => JSON.parse(json.replace(/^\uFEFF/, ''))),
    ]);
    requireEvidence(runtime.passed === true && runtime.networkLogin === false && runtime.steps.length === 1 && runtime.steps[0].name === phase,
        'Expected a successful offline run containing only initial-abbey');
    const [header, first] = frameCsv.replace(/^\uFEFF/, '').split(/\r?\n/, 2);
    const values = first?.split(',') ?? [];
    const frame = Object.fromEntries(header.split(',').map((field, index) => [field, values[index]]));
    const firstSampleSinceSetupMs = Number(frame.intervalEndSinceSetupMs);
    requireEvidence(frame.phase === phase && frame.kind === 'ordinary' && frame.previousSampleFrame === ''
        && frame.intervalStartSinceSetupMs !== '' && Number(frame.intervalStartSinceSetupMs) === 0
        && firstSampleSinceSetupMs > 0 && Math.abs(firstSampleSinceSetupMs - Number(frame.wallFrameMs)) < 0.001,
        'Expected the original first ordinary interval starting at route setup');

    const streaming = streamingFromLog(clientLog, frame);
    const firstSceneDrawBeforeFirstSample = timers.firstSceneDrawAfterRouteSetup.endSinceSetupMs <= firstSampleSinceSetupMs;
    console.log(JSON.stringify({
        route: phase,
        timers,
        firstOrdinarySample: {
            engineFrame: Number(frame.engineFrame),
            sinceSetupMs: roundMs(firstSampleSinceSetupMs),
            pendingTiles: Number(frame.pendingTiles),
        },
        streaming,
        firstSceneDrawBeforeFirstSample,
        firstSceneDrawBeforeAnyInitialTileLoaded: firstSceneDrawBeforeFirstSample && streaming.firstSampleToFirstTileMs > 0 ? true : null,
    }, null, 2));
}

main(process.argv[2]).catch(error => {
    console.error(error.message);
    process.exitCode = 1;
});
