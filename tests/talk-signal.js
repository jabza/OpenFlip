// The other side for talk-signal.py: Signal's own mock server, and people with
// accounts there. Takes a JSON object in each line and answers with one. What the
// people hear comes as lines too.
//
//     NODE_PATH=WORK/node_modules node tests/talk-signal.js SETUP.json
const fs = require('fs'), crypto = require('crypto'), { Readable } = require('stream');
const { Server, EMPTY_DATA_MESSAGE, ReceiptType, ServiceIdKind, EnvelopeType } = require('@signalapp/mock-server');
const WebSocket = require('ws');
const base = require.resolve('@signalapp/mock-server/package.json').replace(/package.json$/, '');
const { Connection } = require(base + 'src/server/ws');
const { encryptAttachment } = require(base + 'src/crypto');
const { attachmentToPointer } = require(base + 'src/data/attachment');
const { signalservice: Proto } = require(base + 'protos/compiled');
const { ProfileKey } = require('@signalapp/libsignal-client/zkgroup');
const libsignal = require('@signalapp/libsignal-client');
// The mock only knows files that come in one go. Signal's CDN, and this, take them in pieces too.
require(require.resolve('@tus/server').replace(/index.js$/, 'handlers/BaseHandler.js')).BaseHandler.prototype.getFileIdFromRequest = (req) => req.url.replace(/^(\/cdn3)?\/+/, '');

const plain = (k, v) => typeof v === 'bigint' ? Number(v) : v?.type === 'Buffer' ? Buffer.from(v.data).toString('hex') : k === '$unknown' ? undefined : v;
const bytes = (o) => o instanceof Uint8Array ? Buffer.from(o).toString('hex') : Array.isArray(o) ? o.map(bytes) : o && typeof o === 'object' ? Object.fromEntries(Object.entries(o).filter(([, v]) => v != null).map(([k, v]) => [k, bytes(v)])) : o;
const say = (o) => process.stdout.write(JSON.stringify(bytes(o), plain) + '\n');

const server = new Server({ cdn3Path: process.env.CDN });
const people = [];
let sealed;   // Whether the last one came without its sender's name on it
const groups = [];
let phone, limited;

function listen(n, p) {
    const hear = async (what, next) => { for (;;) { const m = await next(); say({ heard: what, by: n, from: m.source.aci, number: m.source.number, sealed, kind: m.serviceIdKind, ...(m.dataMessage ?? m.receiptMessage ?? m.editMessage ?? { at: m.timestamp }), pni: m.content.pniSignatureMessage }); } };
    hear('message', () => p.waitForMessage()); hear('receipt', () => p.waitForReceipt()); hear('edit', () => p.waitForEditMessage()); hear('unread', () => p.waitForDecryptionError());
}

const member = () => ({ device: phone.device, profileKey: phone.profileKey });
const content = (c) => ({ content: c, pniSignatureMessage: null, senderKeyDistributionMessage: null });
const data = (o, at) => ({ ...EMPTY_DATA_MESSAGE, timestamp: BigInt(at), ...o });
const binary = (aci) => libsignal.ServiceId.parseFromServiceIdString(aci).getServiceIdBinary();
const opt = (o, group) => ({ timestamp: o.at, sealed: !!o.sealed, serviceIdKind: o.pni ? ServiceIdKind.PNI : ServiceIdKind.ACI, group, distributionId: o.key_of });

/// As tests/talk-calls.py says it. Its numbers are too large for JavaScript's own.
const parts = (c) => {
    const hex = (b) => Buffer.from(b).toString('hex'), all = [];
    if (c.offer) all.push([c.offer.id, { Offer: { video: c.offer.type === 1, opaque: hex(c.offer.opaque) } }]);
    if (c.answer) all.push([c.answer.id, { Answer: { opaque: hex(c.answer.opaque) } }]);
    if (c.iceUpdate?.length) all.push([c.iceUpdate[0].id, { Ice: c.iceUpdate.map((i) => hex(i.opaque)) }]);
    if (c.hangup) all.push([c.hangup.id, { Hangup: { kind: c.hangup.type ?? 0, device: c.hangup.deviceId ?? 0 } }]);
    if (c.busy) all.push([c.busy.id, 'Busy']);
    return all.map(([id, part]) => ({ id: String(id), part }));
};

const doing = {
    async person({ name }) {
        const p = await server.createPrimaryDevice({ profileName: name });
        people.push(p); listen(people.length - 1, p);
        // The mock doesn't know calls.
        const by = people.length - 1, decrypt = p.decrypt.bind(p);
        let last;   // A sealed one comes by twice.
        p.decrypt = async (...a) => { const r = await decrypt(...a), c = r.content.content?.callMessage; if (c && c !== last) say({ heard: 'call', by, device: c.destinationDeviceId, parts: parts(c) }); last = c; return r; };
        return { aci: p.device.aci, pni: p.device.pni, number: p.device.number, profile: p.profileKey.serialize() };
    },
    async phone({ aci, profile }) {
        phone = { device: await server.getDeviceByServiceId(aci), profileKey: new ProfileKey(Buffer.from(profile, 'hex')) };
        for (const p of people) await doing.meet({ who: people.indexOf(p) });
        return { aci: phone.device.aci, pni: phone.device.pni };
    },
    async meet({ who, pni }) { const kind = pni ? ServiceIdKind.PNI : ServiceIdKind.ACI; await people[who].addSingleUseKey(phone.device, await phone.device.popSingleUseKey(kind), kind); return {}; },
    async text(o) {
        const group = groups[o.group];
        const extra = {};
        if (o.quote) extra.quote = { id: BigInt(o.quote.at), authorAciBinary: libsignal.ServiceId.parseFromServiceIdString(o.quote.who).getRawUuidBytes(), text: o.quote.text, attachments: [], bodyRanges: [], type: 0, authorAci: null };
        if (o.react) extra.reaction = { emoji: o.react.emoji, remove: !!o.react.remove, targetAuthorAciBinary: libsignal.ServiceId.parseFromServiceIdString(o.react.who).getRawUuidBytes(), targetSentTimestamp: BigInt(o.react.at), targetAuthorAci: null };
        if (o.remove) extra.delete = { targetSentTimestamp: BigInt(o.remove) };
        if (o.timer != null) { extra.expireTimer = o.timer; extra.expireTimerVersion = o.turn ?? 1; if (o.only) extra.flags = Proto.DataMessage.Flags.EXPIRATION_TIMER_UPDATE; }
        if (o.files) extra.attachments = await Promise.all(o.files.map(async (f) => {
            const sealed = encryptAttachment(Buffer.from(f.bytes, 'hex'));
            return { ...attachmentToPointer(await server.storeAttachment(sealed.blob), sealed), contentType: f.type, fileName: f.name ?? null, flags: f.flags ?? null, width: f.width ?? null, height: f.height ?? null, caption: null };
        }));
        const message = data({ body: o.text ?? null, groupV2: group?.toContext() ?? null, profileKey: o.key === false ? null : people[o.who].profileKey.serialize(), ...extra }, o.at);
        await people[o.who].sendRaw(phone.device, content(o.edit ? { editMessage: { targetSentTimestamp: BigInt(o.edit), dataMessage: message } } : { dataMessage: message }), opt(o, group));
        return {};
    },
    async share({ who, at }) { return { key_of: await people[who].sendSenderKey(phone.device, { timestamp: at, sealed: true }) }; },
    async later(o) { doing.text(o).catch(() => {}); return {}; },
    async signed(o) { await people[o.who].sendText(phone.device, o.text, { timestamp: o.at, sealed: true, withProfileKey: true, withPniSignature: true }); return {}; },
async spoiled(o) {
        const e = Proto.Envelope.decode(await people[o.who].encryptText(phone.device, 'Nobody reads this', { timestamp: o.at, sealed: false }));
        e.content[e.content.length - 20] ^= 1;
        await server.send(phone.device, Buffer.from(Proto.Envelope.encode(e)));
        return {};
    },
    async read(o) { await people[o.who].sendReceipt(phone.device, { type: o.read ? ReceiptType.Read : ReceiptType.Delivery, messageTimestamps: o.list, timestamp: o.at }); return {}; },
    async group(o) { const g = await people[o.who].createGroup({ title: o.title, members: [...o.members.map((i) => people[i]), ...(o.phone ? [member()] : [])] }); groups.push(g); return { group: groups.length - 1, master: g.masterKey }; },
    async file({ pointer: p }) {
        const sealed = Buffer.from(await open(p), 'binary'), key = Buffer.from(p.key, 'hex');
        if (crypto.createHash('sha256').update(sealed).digest('hex') !== p.digest) throw new Error('Not the same file');
        const aes = crypto.createDecipheriv('aes-256-cbc', key.subarray(0, 32), sealed.subarray(0, 16));
        return { bytes: Buffer.concat([aes.update(sealed.subarray(16, -32)), aes.final()]).subarray(0, p.size) };
    },
    async lock({ aci, token }) { server.setRegistrationLockToken(aci, token); return {}; },
    async limit({ who }) { limited = { source: phone.device.aci, target: people[who].device.aci }; server.rateLimit(limited); return {}; },
    async call({ who, id, part, at }) {
        id = BigInt(id);
        const raw = (h) => Buffer.from(h, 'hex'), c = { offer: null, answer: null, iceUpdate: [], busy: null, hangup: null, destinationDeviceId: null, opaque: null };
        if (part.Offer) c.offer = { id, type: part.Offer.video ? 1 : 0, opaque: raw(part.Offer.opaque) };
        if (part.Answer) c.answer = { id, opaque: raw(part.Answer.opaque) };
        if (part.Ice) c.iceUpdate = part.Ice.map((i) => ({ id, opaque: raw(i) }));
        if (part.Hangup) c.hangup = { id, type: part.Hangup.kind, deviceId: part.Hangup.device };
        if (part === 'Busy') c.busy = { id };
        await people[who].sendRaw(phone.device, content({ callMessage: c }), opt({ at }));
        return {};
    },
    async keys({ who }) { const raw = (k) => Buffer.from(k.serialize()).subarray(1); return { mine: raw(people[who].getPublicKey(ServiceIdKind.ACI)), theirs: raw(await phone.device.getIdentityKey()) }; },
    async drop() { for (const c of sockets) c.terminate(); return {}; },
};

// Signal's real server takes nothing for an answer where the mock wants the word left out.
class Lenient extends Connection {
    async handleRequest(request) {
        // Two phones on one computer find each other without these servers.
        if (request.path === '/v2/calling/relays') return { status: 200, message: 'OK', headers: ['content-type:application/json'], body: Buffer.from(JSON.stringify({ relays: [{ username: 'u', password: 'p', ttl: 60, urls: ['stun:127.0.0.1:9'] }] })) };
        try {
            const body = JSON.parse(Buffer.from(request.body).toString(), (k, v) => v === null ? undefined : v);
            if (body.client) body.client = 'android';
            const about = body.accountAttributes;
            if (about) { about.recoveryPassword ??= ''; about.unidentifiedAccessKey = [...Buffer.from(about.unidentifiedAccessKey, 'base64')]; }
            if (request.path === '/v1/accounts/attributes') body.recoveryPassword ??= '';
            if (request.path === '/v1/profile') for (const k of ['about', 'aboutEmoji', 'paymentAddress', 'phoneNumberSharing']) body[k] ??= '';
            request = { ...request, body: Buffer.from(JSON.stringify(body)) };
        } catch { /* not in words */ }
        return super.handleRequest(request);
    }
}

const open = async (p) => { const id = p.attachmentIdentifier; return (id.cdnId && await server.fetchAttachment(String(id.cdnId))) || (id.cdnKey && await server.fetchAttachment(id.cdnKey)) || fs.readFileSync(process.env.CDN + '/attachments/' + id.cdnKey); };
const sockets = new Set();
(async () => {
    await server.listen(0, '127.0.0.1');
    // Our library opens its sockets the older way, which the mock leaves out.
    const ws = new WebSocket.WebSocketServer({ noServer: true });
    server.https.on('upgrade', (req, socket, head) => ws.handleUpgrade(req, socket, head, (s) => { sockets.add(s); s.on('close', () => sockets.delete(s)); new Lenient(req, s, server).start(s).catch(() => s.close()); }));
    // The real server has these pages too.
    const [answer] = server.https.listeners('request');
    server.https.removeAllListeners('request');
    server.https.on('request', async (req, res) => {
        const url = new URL(req.url, 'https://localhost');
        if (url.pathname === '/v1/challenge') {
            let body = ''; for await (const part of req) body += part;
            const { type, token, captcha } = JSON.parse(body), right = type === 'captcha' && token === 'token' && captcha === 'signal-hcaptcha.x.challenge.right';
            if (right) server.stopRateLimiting(limited);
            return res.writeHead(right ? 200 : 428).end();
        }
        if (url.pathname === '/org.signal.chat.keys.Keys/GetPreKeys') {
            // The same as without a name, only wrapped once less
            const all = []; for await (const part of req) all.push(part);
            const body = Buffer.concat(all).subarray(5), more = Buffer.concat([Buffer.from([0, 0, 0, 0, body.length + 2, 0x0a, body.length]), body]);
            return answer(Object.assign(Readable.from([more]), { method: req.method, url: '/org.signal.chat.keys.KeysAnonymous/GetPreKeys', headers: { 'content-type': 'application/grpc' } }), res);
        }
        if (!['/v1/certificate/auth/group', '/v1/groups/'].includes(url.pathname) || req.method !== 'GET') { req.url = req.url.replace('/v2/groups/', '/storageService/v2/groups'); return answer(req, res); }
        const [name, password] = Buffer.from(req.headers.authorization.slice(6), 'base64').toString().split(':');
        if (url.pathname === '/v1/groups/') {
            const one = Buffer.from(name, 'hex'), who = await server.verifyGroupCredentials(one, Buffer.from(password, 'hex')), group = await server.getGroup(one);
            const may = group && (group.getMember(who.getUuidCiphertext()) || group.getPendingMember(who.getUuidCiphertext()) || group.getPendingMember(who.getPniCiphertext()));
            res.writeHead(group ? may ? 200 : 403 : 404);
            return res.end(may ? Buffer.from(Proto.Group.encode(group.state)) : undefined);
        }
        const device = await server.auth(name, password);
        const days = { from: Number(url.searchParams.get('redemptionStartSeconds')), to: Number(url.searchParams.get('redemptionEndSeconds')) };
        res.writeHead(device ? 200 : 401, { 'content-type': 'application/json' });
        res.end(JSON.stringify(device ? { credentials: await server.getGroupCredentials(device, days), callLinkAuthCredentials: [], pni: device.pni.slice(4) } : {}));
    });
    const certs = base + 'certs/';
    const trust = JSON.parse(fs.readFileSync(certs + 'trust-root.json')), zk = JSON.parse(fs.readFileSync(certs + 'zk-params.json'));
    fs.writeFileSync(process.argv[2], JSON.stringify({ url: `https://localhost:${server.address().port}`, ca: fs.readFileSync(certs + 'ca-cert.pem', 'utf8'), trust: trust.publicKey, zk: zk.publicParams }));
    const auth = server.auth.bind(server);
    server.auth = (name, password) => auth(name.length === 36 ? name + '.1' : name, password);
    const handle = server.handleMessage.bind(server);
    server.handleMessage = (source, kind, type, ...more) => { sealed = type === EnvelopeType.SealedSender; return handle(source, kind, type, ...more); };
    say({ ready: true });
    let turn = Promise.resolve();
    require('readline').createInterface({ input: process.stdin }).on('line', (line) => { const o = JSON.parse(line); turn = turn.then(async () => { try { say({ did: o.do, ...await doing[o.do](o) }); } catch (e) { say({ did: o.do, failed: e.stack }); } }); }).on('close', () => process.exit(0));
})();
