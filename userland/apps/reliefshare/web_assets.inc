// SPDX-License-Identifier: Apache-2.0
const char Html[] = R"WEB(<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<meta name="referrer" content="no-referrer">
<title>ReliefShare</title>
<link rel="stylesheet" href="/app.css">
<script src="/app.js" defer></script>
</head>
<body>
<header><h1>ReliefShare</h1><select id="language" aria-label="Language">
<option value="en">English</option><option value="zh">简体中文</option><option value="ja">日本語</option>
</select></header>
<main>
<p id="connection" role="status" aria-live="polite"></p>
<form id="unlock" hidden>
<label for="private-link" data-text="privateLink"></label>
<input id="private-link" type="password" autocomplete="off">
<button type="submit" data-text="connect"></button>
</form>
<div id="content" hidden>
<section class="send">
<h2 data-text="send"></h2>
<p data-text="sendHint"></p>
<label class="pick"><input id="pick" type="file" multiple><span data-text="choose"></span></label>
</section>
<section id="activity" hidden>
<h2 data-text="activity"></h2><div id="transfers" aria-live="polite"></div>
</section>
<section>
<div class="section-title"><h2 data-text="files"></h2><button id="refresh" class="secondary" data-text="refresh"></button></div>
<p id="file-status" role="status"></p><div id="files"></div>
<nav id="pages" hidden><button id="previous" class="secondary" data-text="previous"></button><button id="next" class="secondary" data-text="next"></button></nav>
</section>
<p class="note" data-text="privacy"></p>
</div>
</main>
</body></html>)WEB";

const char Css[] = R"WEB(:root{font-family:Inter,system-ui,-apple-system,"Segoe UI",sans-serif;color:#1d2b3f;background:#f2f5fa;font-size:16px;color-scheme:light}
*{box-sizing:border-box}body{margin:0}header,main{width:min(720px,calc(100% - 32px));margin:auto}
header{display:flex;justify-content:space-between;align-items:center;padding:25px 0 8px}h1{font-size:24px;letter-spacing:-.6px;margin:0;font-weight:750}
select{max-width:128px;border:1px solid #d4dce8;background:white;border-radius:8px;padding:9px;color:inherit;font:inherit;font-size:14px}
main{padding-bottom:32px}#connection{font-size:14px;color:#41607f;min-height:22px;margin:8px 0 20px}
section,#unlock{background:#fff;border:1px solid #e0e6ef;border-radius:16px;padding:24px;margin:0 0 18px;box-shadow:0 3px 13px #21385a05}
h2{font-size:19px;margin:0 0 9px;letter-spacing:-.3px}p{line-height:1.6;color:#5c6e85;margin:8px 0 18px}.send{border-top:4px solid #2470d8}
.pick,button{border:0;border-radius:9px;background:#226bd1;color:white;min-height:44px;padding:12px 18px;font:inherit;font-weight:600;cursor:pointer}
.pick{display:inline-flex;position:relative;align-items:center;justify-content:center;overflow:hidden}.pick input{position:absolute;inset:0;width:100%;height:100%;opacity:0;cursor:pointer}
button:hover,.pick:hover{filter:brightness(.95)}button:disabled{opacity:.5;cursor:default}.secondary{background:#edf3fc;color:#205ca8}.cancel{background:#f4f5f7;color:#7b4050;font-size:13px;padding:8px 12px;min-height:36px}
.section-title{display:flex;align-items:center;justify-content:space-between;gap:12px;margin-bottom:8px}.section-title h2{margin:0}
.section-title button{font-size:13px;min-height:36px;padding:8px 12px}.file,.transfer{padding:15px 0;border-bottom:1px solid #e9edf4}
.file:last-child,.transfer:last-child{border-bottom:0}.file{display:flex;gap:15px;align-items:center;justify-content:space-between}.file-info{min-width:0;flex:1}
.name{font-weight:600;overflow-wrap:anywhere;font-size:15px}.meta{font-size:13px;color:#697c93;margin-top:6px}.file button{font-size:13px;min-height:38px;padding:9px 13px;flex-shrink:0}
.transfer-head{display:flex;align-items:center;justify-content:space-between;gap:14px}.transfer-head .name{min-width:0}
progress{display:block;appearance:none;border:0;border-radius:6px;overflow:hidden;width:100%;height:7px;margin:12px 0 8px;background:#e9eef6}
progress::-webkit-progress-bar{background:#e9eef6}progress::-webkit-progress-value{background:#2975dc;border-radius:6px}progress::-moz-progress-bar{background:#2975dc}
.note{font-size:12px;margin:4px 8px}#pages{display:flex;justify-content:space-between;gap:16px;margin-top:20px}
#unlock label{display:block;margin-bottom:12px;font-weight:600}#private-link{width:100%;padding:12px;font:inherit;border:1px solid #bdcada;border-radius:8px;margin-bottom:14px}
[hidden]{display:none!important}:focus-visible{outline:3px solid #8db7f0;outline-offset:3px}
@media(max-width:450px){section,#unlock{padding:20px}header{padding-top:20px}.pick{width:100%}h1{font-size:23px}}
)WEB";

const char Javascript[] = R"WEB("use strict";
const dictionary = {
en:{connected:"Connected to your computer",connecting:"Connecting…",locked:"Scan the QR code on your computer or paste its private link.",offline:"The computer is unavailable. Check that sharing is running.",privateLink:"Private sharing link",connect:"Connect",send:"Send files to this computer",sendHint:"Choose photos, documents or other files. Existing files are kept and incoming duplicates are renamed.",choose:"Choose files",activity:"Transfers",files:"Shared files",refresh:"Refresh",previous:"Previous",next:"Next",privacy:"Files travel directly over your local network using HTTP. Use a trusted network and keep your private link to yourself.",download:"Download",cancel:"Cancel",empty:"This folder has no shared files yet.",loading:"Loading files…",error:"The transfer could not be completed.",unauthorized:"This link has expired. Scan the current QR code.",active:"Transferring",finishing:"Saving",complete:"Complete",cancelled:"Cancelled",failed:"Failed",queued:"Queued",upload:"To computer",receive:"From computer"},
zh:{connected:"已连接到电脑",connecting:"正在连接…",locked:"扫描电脑上的二维码，或粘贴电脑提供的私人链接。",offline:"暂时无法连接电脑，请检查共享是否正在运行。",privateLink:"私人共享链接",connect:"连接",send:"向电脑发送文件",sendHint:"选择照片、文档或其他文件。已有文件会保留，收到的同名文件会自动改名。",choose:"选择文件",activity:"传输记录",files:"电脑上的共享文件",refresh:"刷新",previous:"上一页",next:"下一页",privacy:"文件通过局域网中的 HTTP 直接传输。请在可信网络中使用，并妥善保管私人链接。",download:"下载",cancel:"取消",empty:"此文件夹暂时没有共享文件。",loading:"正在读取文件…",error:"文件传输失败。",unauthorized:"此链接已失效，请扫描当前二维码。",active:"正在传输",finishing:"正在保存",complete:"已完成",cancelled:"已取消",failed:"失败",queued:"等待中",upload:"发送到电脑",receive:"从电脑接收"},
ja:{connected:"パソコンに接続しました",connecting:"接続中…",locked:"パソコンのQRコードを読み取るか、プライベートリンクを貼り付けてください。",offline:"パソコンに接続できません。共有が実行中か確認してください。",privateLink:"プライベート共有リンク",connect:"接続",send:"パソコンにファイルを送信",sendHint:"写真や書類などを選択します。同名の既存ファイルを保持し、受信ファイルの名前を変更します。",choose:"ファイルを選択",activity:"転送履歴",files:"共有ファイル",refresh:"更新",previous:"前へ",next:"次へ",privacy:"ファイルはローカルネットワーク上のHTTPで直接転送されます。信頼できるネットワークで使用し、リンクを大切に保管してください。",download:"ダウンロード",cancel:"キャンセル",empty:"共有ファイルはまだありません。",loading:"ファイルを読み込み中…",error:"ファイルを転送できませんでした。",unauthorized:"リンクの有効期限が切れました。現在のQRコードを読み取ってください。",active:"転送中",finishing:"保存中",complete:"完了",cancelled:"キャンセル済み",failed:"失敗",queued:"待機中",upload:"パソコンへ",receive:"パソコンから"}
};
const element = id => document.getElementById(id);
let language = navigator.language.startsWith("zh") ? "zh" : navigator.language.startsWith("ja") ? "ja" : "en";
let key = "";
try { key = sessionStorage.getItem("reliefshare-key") || ""; } catch (_) {}
if (/^#[0-9a-f]{64}$/.test(location.hash)) key = location.hash.slice(1);
history.replaceState(null, "", location.pathname);
let connected = false;
let offset = 0;
let fileEntries = [];
let hasMore = false;
let timer = null;
let queue = Promise.resolve();
const records = new Map();
const requests = new Map();
const text = name => dictionary[language][name] || name;
const newId = () => Array.from(crypto.getRandomValues(new Uint8Array(12)), n => n.toString(16).padStart(2, "0")).join("");
function size(bytes) {
    if (bytes < 1024) return bytes + " B";
    const units = ["KiB", "MiB", "GiB", "TiB"];
    let value = bytes / 1024, unit = 0;
    while (value >= 1024 && unit < units.length - 1) { value /= 1024; ++unit; }
    return value.toFixed(value < 10 ? 1 : 0) + " " + units[unit];
}
function node(tag, className, value) {
    const result = document.createElement(tag);
    if (className) result.className = className;
    if (value !== undefined) result.textContent = value;
    return result;
}
function status(message) { element("connection").textContent = text(message); }
async function api(path, options = {}) {
    options.headers = Object.assign({}, options.headers, {Authorization:"Bearer " + key});
    options.credentials = "same-origin";
    options.cache = "no-store";
    const response = await fetch(path, options);
    const result = await response.json();
    if (!response.ok) {
        const failure = new Error(result.error || "error");
        failure.status = response.status;
        throw failure;
    }
    return result;
}
function renderFiles() {
    element("files").replaceChildren();
    element("file-status").textContent = fileEntries.length ? "" : text("empty");
    for (const file of fileEntries) {
        const row = node("div", "file");
        const info = node("div", "file-info");
        info.append(node("div", "name", file.name), node("div", "meta", size(file.size)));
        const button = node("button", "", text("download"));
        button.onclick = () => {
            const id = newId();
            records.set(id, {id, name:file.name, upload:false, bytes:0, total:file.size, status:"queued"});
            renderTransfers();
            const link = node("a");
            link.href = "/api/download?name=" + encodeURIComponent(file.name) + "&id=" + id;
            link.download = "";
            document.body.append(link);
            link.click();
            link.remove();
        };
        row.append(info, button);
        element("files").append(row);
    }
    element("pages").hidden = !offset && !hasMore;
    element("previous").disabled = offset === 0;
    element("next").disabled = !hasMore;
}
async function refreshFiles() {
    const result = await api("/api/files?offset=" + offset);
    fileEntries = result.files;
    hasMore = result.more;
    renderFiles();
}
async function cancel(id) {
    const record = records.get(id);
    if (!record) return;
    record.status = "cancelled";
    if (requests.has(id)) requests.get(id).abort();
    try { await api("/api/cancel?id=" + id, {method:"POST"}); } catch (_) {}
    renderTransfers();
}
function renderTransfers() {
    element("activity").hidden = records.size === 0;
    element("transfers").replaceChildren();
    const completed = Array.from(records.values()).filter(record =>
        !requests.has(record.id) && !["active", "queued", "finishing"].includes(record.status));
    for (const record of completed.slice(0, Math.max(0, completed.length - 128)))
        records.delete(record.id);
    const visible = Array.from(records.values()).reverse();
    for (const record of visible) {
        const row = node("div", "transfer");
        const head = node("div", "transfer-head");
        head.append(node("div", "name", record.name));
        if (record.status === "active" || record.status === "queued") {
            const button = node("button", "cancel", text("cancel"));
            button.onclick = () => cancel(record.id);
            head.append(button);
        }
        const progress = node("progress");
        progress.max = record.total || 1;
        progress.value = record.status === "complete" ? progress.max : record.bytes;
        progress.setAttribute("aria-label", record.name);
        const detail = text(record.upload ? "upload" : "receive") + " · " +
            size(record.bytes) + " / " + size(record.total) + " · " + text(record.status);
        row.append(head, progress, node("div", "meta", detail));
        element("transfers").append(row);
    }
}
function upload(file, id) {
    return new Promise(resolve => {
        const record = records.get(id);
        if (!connected || record.status === "cancelled") { resolve(); return; }
        record.status = "active";
        const request = new XMLHttpRequest();
        requests.set(id, request);
        request.open("PUT", "/api/upload?name=" + encodeURIComponent(file.name) + "&id=" + id);
        request.setRequestHeader("Authorization", "Bearer " + key);
        request.setRequestHeader("Content-Type", "application/octet-stream");
        request.upload.onprogress = event => {
            record.bytes = event.loaded;
            renderTransfers();
        };
        const finish = state => {
            record.status = state;
            requests.delete(id);
            renderTransfers();
            resolve();
        };
        request.onload = () => {
            if (request.status === 201) {
                try {
                    record.name = JSON.parse(request.responseText).name;
                    record.bytes = file.size;
                    finish("complete");
                    refreshFiles().catch(() => status("offline"));
                } catch (_) { finish("failed"); }
            } else {
                finish(record.status === "cancelled" ? "cancelled" : "failed");
            }
        };
        request.onerror = () => finish("failed");
        request.onabort = () => finish("cancelled");
        request.send(file);
    });
}
async function poll() {
    if (!connected) return;
    try {
        const result = await api("/api/transfers");
        for (const record of result.transfers) {
            const previous = records.get(record.id);
            if (requests.has(record.id) && previous && record.status === "active")
                record.bytes = Math.max(record.bytes, previous.bytes);
            if (previous) Object.assign(previous, record);
            else records.set(record.id, record);
        }
        renderTransfers();
        status("connected");
    } catch (error) {
        status(error.status === 401 ? "unauthorized" : "offline");
    }
    timer = setTimeout(poll, 1000);
}
async function connect() {
    clearTimeout(timer);
    status("connecting");
    try {
        await api("/api/session", {method:"POST"});
        try { sessionStorage.setItem("reliefshare-key", key); } catch (_) {}
        connected = true;
        element("unlock").hidden = true;
        element("content").hidden = false;
        status("connected");
        await refreshFiles();
        poll();
    } catch (error) {
        connected = false;
        element("unlock").hidden = false;
        element("content").hidden = true;
        status(error.status === 401 ? "unauthorized" : "offline");
    }
}
function translate() {
    document.documentElement.lang = language;
    element("language").value = language;
    for (const item of document.querySelectorAll("[data-text]"))
        item.textContent = text(item.dataset.text);
    status(connected ? "connected" : "locked");
    renderFiles();
    renderTransfers();
}
element("language").onchange = event => { language = event.target.value; translate(); };
element("pick").onchange = event => {
    for (const file of event.target.files) {
        const id = newId();
        records.set(id, {id, name:file.name, upload:true, bytes:0, total:file.size, status:"queued"});
        queue = queue.then(() => upload(file, id));
    }
    renderTransfers();
    event.target.value = "";
};
element("refresh").onclick = () => refreshFiles().catch(() => status("offline"));
element("previous").onclick = () => { offset = Math.max(0, offset - 100); refreshFiles().catch(() => status("offline")); };
element("next").onclick = () => { offset += 100; refreshFiles().catch(() => status("offline")); };
element("unlock").onsubmit = event => {
    event.preventDefault();
    const entered = element("private-link").value.trim();
    const fragment = entered.includes("#") ? entered.slice(entered.lastIndexOf("#") + 1) : entered;
    if (/^[0-9a-f]{64}$/.test(fragment)) { key = fragment; connect(); }
};
translate();
if (/^[0-9a-f]{64}$/.test(key)) connect();
)WEB";
