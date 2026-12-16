// Run with node --test test/analytics/test_webtool.cjs. No network or real downloads.
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const test = require('node:test');
const vm = require('node:vm');

const staticDir = path.join(__dirname, '../../core/src/server/static');
const source = fs.readFileSync(path.join(staticDir, 'app.js'), 'utf8');
const html = fs.readFileSync(path.join(staticDir, 'index.html'), 'utf8');
const hook = html.match(/window\.managerBeforeSend = [\s\S]*?\n    <\/script>/)[0].split('</script>')[0];
const sample = { Filename: 'private-recording.wav', SliceStart: [0], SliceStop: [1] };

function workspace(main = false) {
    const events = [], uploads = [], downloads = [];
    const context = vm.createContext({
        console: { log() {}, error() {} },
        setTimeout() {},
        window: {
            location: { pathname: main ? '/tool' : '/private-project' },
            addEventListener() {}, clearTimeout() {}, setTimeout() {},
            URL: { createObjectURL() { return 'blob:test'; }, revokeObjectURL() {} },
        },
        document: {
            readyState: 'complete', cookie: '', getElementById() { return { style: {} }; },
            getElementsByClassName() { return [{ style: {} }]; },
            createElement() { return { click() { downloads.push(this.download); } }; },
            body: { appendChild() {}, removeChild() {} },
        },
        Vue: function (options) {
            return { ...options.data, ...options.methods, $set(obj, key, value) { obj[key] = value; } };
        },
        XMLHttpRequest: class {
            upload = {};
            open() {}
            send() { uploads.push(this); }
        },
        FormData: class { append() {} },
        Blob, fetch: async () => new Response('PK-test', { headers: { 'Content-Type': 'application/zip' } }),
    });
    // The Go handler tests independently verify the page selection in the rendered hook.
    vm.runInContext(hook.replace(/\[\[ if .IsMain \]\](.*?)\[\[ else \]\](.*?)\[\[ end \]\]/, main ? '$1' : '$2'), context);
    const { window } = context;
    window.umami = {
        track(name, data) {
            const payload = window.managerBeforeSend('event', {
                url: '/private-project?q=private#private', referrer: '/private-source',
                title: 'Zeptocore · private-project', name, data,
            });
            const body = JSON.stringify(payload);
            events.push(JSON.parse(body));
        },
    };
    vm.runInContext(source + '\nglobalThis.receive = socketMessageListener;', context);
    context.socket = { send() {} };
    const receive = message => context.receive({ data: JSON.stringify(message) });
    return { context, app: context.app, window, receive, events, uploads, downloads };
}

test('pageviews and desktop links use anonymous paths and fixed labels', () => {
    for (const main of [true, false]) {
        const { app, events, window } = workspace(main);
        window.umami.track();
        assert.deepEqual(events[0], { url: main ? '/tool' : '/workspace', referrer: '', title: 'Sample Manager' });
        for (const [, platform, architecture] of html.matchAll(/data-platform="([^"]+)" data-architecture="([^"]+)"/g)) {
            app.trackDesktopDownload({ platform, architecture }, 'footer');
        }
        assert.deepEqual(events.slice(1).map(e => [e.name, e.data.platform, e.data.architecture]), [
            ['desktop-download', 'macos', 'arm64'], ['desktop-download', 'macos', 'x86_64'],
            ['desktop-download', 'windows', 'x64'], ['desktop-download', 'linux', 'x86_64'],
        ]);
        assert.ok(events.slice(1).every(e => e.data.source === 'footer'));
        app.trackDesktopDownload({ platform: 'windows', architecture: 'x64', href: '/private' }, 'modal');
        assert.deepEqual(events.at(-1).data, { platform: 'windows', architecture: 'x64', source: 'modal' });
        assert.doesNotMatch(JSON.stringify(events), /private/);
    }
});

test('accepted uploads report per-batch totals and processing counts one active use', () => {
    const { app, uploads, events, receive } = workspace();
    const files = [{ name: sample.Filename, size: 250000 }, { size: 1000000 }];
    app.uploadAudioFiles(files);
    files.length = 0;
    app.uploadAudioFiles([{ size: 500000 }]);
    app.uploadAudioFiles([{ size: 99 }]);
    app.uploadAudioFiles([{ size: 100 }]);
    Object.assign(uploads[2], { status: 500, response: { success: true } }).onload();
    Object.assign(uploads[3], { status: 200, response: { success: false } }).onload();
    for (const index of [1, 0]) {
        Object.assign(uploads[index], { status: 200, response: { success: true } }).onload();
    }
    receive({ action: '', error: 'private processing failure' });
    assert.deepEqual(events.map(e => [e.name, e.data]), [
        ['samples-uploaded', { fileCount: 1, sizeMB: 0.5 }],
        ['samples-uploaded', { fileCount: 2, sizeMB: 1.25 }],
    ]);
    receive({ action: 'processed', file: sample });
    receive({ action: 'connected', message: 'reconnect' });
    receive({ action: 'processed', file: sample });
    app.clearCurrentBank();
    assert.deepEqual(events.slice(2).map(e => [e.name, e.data]), [
        ['manager-used', { action: 'import' }], ['sample-edited', { category: 'remove' }],
    ]);
    assert.doesNotMatch(JSON.stringify(events), /private/);
});

test('restoring, saving, previewing and invalid controls do not count as edits', () => {
    const { app, receive, events, context } = workspace();
    receive({ action: 'getstate', state: JSON.stringify({ banks: [{ files: [sample, sample] }] }) });
    app.saveState();
    context.wsf = { setTime() {}, setVolume() {}, play() {} };
    app.toggleSamplePlayback();
    app.trackControlEdit({ isTrusted: false }, 'settings');
    app.trackControlEdit({ isTrusted: true, target: { validity: { valid: true }, id: 'startTempoBpm', value: '0' } }, 'settings');
    app.trackControlEdit({ isTrusted: true, target: { validity: { valid: true }, value: '10', matches: () => false } }, 'sample');
    assert.deepEqual(events, []);
    app.swapFiles(0, 1);
    app.clearCurrentBank();
    assert.deepEqual(events.map(e => [e.name, e.data]), [
        ['manager-used', { action: 'edit' }], ['sample-edited', { category: 'reorder' }],
    ]);
    const merged = workspace();
    merged.receive({ action: 'processed', merged: true, file: sample });
    assert.deepEqual(merged.events.map(e => e.data), [{ action: 'edit' }, { category: 'merge' }]);
});

test('only a confirmed workspace copy counts and redirects', () => {
    const { receive, events, window } = workspace();
    receive({ action: 'copyworkspace', error: 'private failure', success: false });
    receive({ action: 'copyworkspace', error: '', success: false });
    assert.deepEqual(events, []);
    assert.equal(window.location.pathname, '/private-project');
    receive({ action: 'copyworkspace', error: '', success: true, message: 'private-copy' });
    assert.equal(window.location, '/private-copy');
    assert.deepEqual(events.map(e => e.name), ['manager-used', 'workspace-copied']);
    assert.equal(events[0].data.action, 'copy');
    assert.doesNotMatch(JSON.stringify(events), /private/);
});

test('ZIP metrics reflect the submitted banks and require a successful response', async () => {
    const { context, app, events, downloads } = workspace();
    let invitations = 0;
    app.offerDesktopManager = () => {
        assert.equal(app.uploading, false);
        invitations++;
    };
    const success = context.fetch;
    for (const response of [new Response('error', { status: 500 }), new Response('html'),
        new Response('', { headers: { 'Content-Type': 'application/zip' } })]) {
        context.fetch = async () => response;
        await app.submitForm(false);
        assert.equal(app.uploading, false);
    }
    assert.deepEqual(events, []);
    assert.deepEqual(downloads, []);
    assert.equal(invitations, 0);
    context.fetch = success;
    app.banks[0].files.push(sample, sample);
    app.banks[3].files.push(sample);
    const pending = app.submitForm(false);
    app.banks[3].files.length = 0;
    await pending;
    await app.submitForm(true);
    assert.equal(downloads.length, 2);
    assert.equal(invitations, 1);
    assert.deepEqual(events.map(e => [e.name, e.data]), [
        ['manager-used', { action: 'export' }],
        ['samples-exported', { sampleCount: 3, bankCount: 2 }],
        ['settings-exported', undefined],
    ]);
    assert.doesNotMatch(JSON.stringify(events), /private/);
    const settings = workspace();
    await settings.app.submitForm(true);
    assert.equal(settings.events[0].data.action, 'settings-export');
});

test('an early edit is reported once if the tracker finishes loading later', async () => {
    const { context, app, window, events } = workspace();
    const tracker = window.umami;
    window.umami = undefined;
    context.document.readyState = 'interactive';
    const listeners = [];
    window.addEventListener = (type, callback) => {
        assert.equal(type, 'load');
        listeners.push(callback);
    };
    app.banks[0].files.push(sample);
    app.clearCurrentBank();
    assert.equal(app.banks[0].files.length, 0);
    assert.deepEqual(events, []);
    window.umami = tracker;
    listeners.forEach(callback => callback());
    await Promise.resolve();
    assert.deepEqual(events.map(e => e.name), ['manager-used', 'sample-edited']);
});

test('missing, throwing, or rejecting trackers never prevent manager actions', async () => {
    for (const tracker of [undefined, { track() { throw Error(); } }, { track: async () => { throw Error(); } }]) {
        const { window, app, uploads, downloads, receive } = workspace();
        window.umami = tracker;
        app.uploadAudioFiles([{ size: 100 }]);
        Object.assign(uploads[0], { status: 200, response: { success: true } }).onload();
        receive({ action: 'processed', file: sample });
        assert.equal(app.banks[0].files.length, 1);
        app.clearCurrentBank();
        assert.equal(app.banks[0].files.length, 0);
        await app.submitForm(true);
        assert.equal(downloads.length, 1);
    }
});

test('desktop downloads only recommend a compatible build', async () => {
    const { context } = workspace();
    const detect = context.desktopDownloadTarget;
    const hints = (platform, architecture, bitness = '64') => ({
        userAgentData: { platform, getHighEntropyValues: async () => ({ architecture, bitness }) },
    });
    assert.equal(await detect(hints('macOS', 'arm')), 'macos-arm64');
    assert.equal(await detect(hints('macOS', 'x86')), 'macos-x86_64');
    assert.equal(await detect(hints('Windows', 'x86')), 'windows-x64');
    assert.equal(await detect(hints('Linux', 'x86')), 'linux-x86_64');
    assert.equal(await detect({ platform: 'Win32', userAgent: 'Windows NT 10.0; Win64; x64' }), 'windows-x64');
    assert.equal(await detect({ platform: 'Linux x86_64' }), 'linux-x86_64');
    const mac = { platform: 'MacIntel', userAgent: 'Macintosh; Intel Mac OS X' };
    assert.equal(await detect(mac), 'macos');
    assert.equal(await detect({ ...mac, userAgentData: { getHighEntropyValues: async () => { throw Error(); } } }), 'macos');
    for (const device of [{ ...mac, maxTouchPoints: 5 }, { platform: 'Linux x86_64', userAgent: 'Android' },
        hints('Linux', 'arm'), hints('Windows', 'x86', '32'), { platform: 'iPhone' }, {}]) {
        assert.equal(await detect(device), '');
    }
});

test('workspace and export prompts share three days of quiet and stop after a download', async () => {
    const { app, context } = workspace();
    let now = Date.now();
    const store = new Map();
    context.Date = { now: () => now };
    context.localStorage = { getItem: key => store.get(key), setItem: (key, value) => store.set(key, value) };
    context.navigator = { platform: 'Linux x86_64' };
    const banner = { offsetHeight: 60 };
    context.document.getElementById = () => banner;
    context.document.querySelectorAll = () => [{ href: '/desktop', dataset: { platform: 'linux', architecture: 'x86_64' } }];
    context.document.querySelector = () => null;
    app.$nextTick = async () => {};
    let shown = 0;
    app.$refs = { desktopInvite: { dataset: { autoInvite: 'true' }, showModal() { shown++; }, close() {} } };
    await app.prepareDesktopDownloads();
    assert.equal(app.desktopBuilds[0].href, '/desktop');
    assert.equal(app.desktopTarget, 'linux-x86_64');
    assert.equal(shown, 0);
    await app.offerDesktopManager();
    banner.offsetHeight = 0;
    for (const field of ['activeUploads', 'processing', 'playingSample', 'selectedFile', 'isAudioDragOver']) {
        const original = app[field];
        app[field] = field === 'selectedFile' ? 0 : true;
        await app.offerDesktopManager();
        app[field] = original;
    }
    assert.equal(shown, 0);
    await app.offerDesktopManager();
    assert.equal(shown, 1);
    app.dismissDesktopInvite();
    now += 72 * 60 * 60 * 1000 - 1;
    await app.offerDesktopManager();
    assert.equal(shown, 1);
    now++;
    await app.offerDesktopManager();
    assert.equal(shown, 2);
    delete app.$refs.desktopInvite.dataset.autoInvite;
    store.clear();
    await app.offerDesktopManager();
    assert.equal(shown, 2);
    await app.offerDesktopManager({ preview: true });
    assert.equal(shown, 3);
    app.dismissDesktopInvite();
    assert.equal(store.size, 0);
    app.$refs.desktopInvite.dataset.autoInvite = 'true';
    app.trackDesktopDownload(app.desktopBuilds[0], 'modal');
    now += 100 * 24 * 60 * 60 * 1000;
    await app.offerDesktopManager();
    delete context.localStorage;
    await app.offerDesktopManager();
    assert.equal(shown, 3);
});
