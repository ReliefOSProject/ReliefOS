#!/usr/bin/env node
/* Browser regression for a generated website and both published manuals. */
import assert from "node:assert/strict";
import {createReadStream} from "node:fs";
import {mkdir, stat, writeFile} from "node:fs/promises";
import {createServer} from "node:http";
import {createRequire} from "node:module";
import {extname, resolve, sep} from "node:path";
import {pipeline} from "node:stream/promises";
import {pathToFileURL} from "node:url";

const require = createRequire(import.meta.url);
const {chromium} = require(process.env.PLAYWRIGHT_MODULE || "playwright");
const [siteArgument, outputArgument] = process.argv.slice(2);
assert(siteArgument && outputArgument, "usage: test-site-interactions.mjs SITE SCREENSHOT_DIRECTORY");
const site = resolve(siteArgument);
const output = resolve(outputArgument);
await mkdir(output, {recursive: true});
const mount = "/projects/ReliefOS preview/";
const types = {".html": "text/html", ".css": "text/css", ".js": "text/javascript"};
const server = createServer(async (request, response) => {
    try {
        const path = decodeURIComponent(new URL(request.url, "http://localhost").pathname);
        assert(path.startsWith(mount));
        let file = resolve(site, path.slice(mount.length));
        assert(file === site || file.startsWith(site + sep));
        if ((await stat(file)).isDirectory()) file = resolve(file, "index.html");
        response.setHeader("Content-Type", (types[extname(file)] || "application/octet-stream") + "; charset=utf-8");
        await pipeline(createReadStream(file), response);
    } catch {
        if (response.headersSent) response.destroy();
        else response.writeHead(404).end();
    }
});
await new Promise(done => server.listen(0, "127.0.0.1", done));
const origin = "http://127.0.0.1:" + server.address().port;
const base = origin + encodeURI(mount);
let browser;
let lastPage;
const checks = [];
const errors = [];

async function check(name, action) {
    try {
        await action();
    } catch (error) {
        if (lastPage && !lastPage.isClosed()) {
            await lastPage.screenshot({path: resolve(output, "failure.png")});
            await writeFile(resolve(output, "failure.html"), await lastPage.content());
        }
        process.stderr.write(JSON.stringify({name, errors, url: lastPage?.url()}, null, 2) + "\n");
        throw error;
    }
    checks.push(name);
    process.stdout.write("PASS " + name + "\n");
}

async function openPage(context) {
    const page = await context.newPage();
    lastPage = page;
    page.on("pageerror", error => errors.push(error.message));
    page.on("response", response => {
        if (response.status() >= 400 && ["script", "stylesheet", "document"].includes(response.request().resourceType())) {
            errors.push(response.status() + " " + response.url());
        }
    });
    return page;
}

async function visit(page, path) {
    lastPage = page;
    await page.goto(base + path);
    await page.waitForSelector("#site-language");
}

async function checkWidth(page, width) {
    const actual = await page.evaluate(() => document.documentElement.scrollWidth);
    assert(actual <= width, "horizontal overflow: " + actual + " > " + width);
}

try {
    browser = await chromium.launch({executablePath: process.env.BROWSER_EXECUTABLE});
    const context = await browser.newContext({colorScheme: "light"});
    await context.grantPermissions(["clipboard-read", "clipboard-write"], {origin});
    const page = await openPage(context);
    for (const [language, prefix] of [["zh-CN", ""], ["en", "en/"], ["ja", "ja/"]]) {
        for (const width of [1280, 390, 320]) {
            await check(language + " download layout at " + width, async () => {
                await page.setViewportSize({width, height: 900});
                await visit(page, prefix + "download/index.html");
                assert.equal(await page.locator("#site-language").inputValue(), language);
                assert.equal(await page.locator(".requirements").count(), 2);
                assert.equal(await page.locator(".requirements tbody tr").count(), 12);
                await checkWidth(page, width);
            });
            await check(language + " homepage and package catalog at " + width, async () => {
                for (const path of ["index.html", "rpr/index.html"]) {
                    await visit(page, prefix + path);
                    assert.equal(await page.locator("#site-language").inputValue(), language);
                    await checkWidth(page, width);
                }
            });
        }
    }
    await check("language switching preserves query and section", async () => {
        await visit(page, "download/index.html?preview=1#system-requirements");
        await page.locator("#site-language").selectOption("en");
        await page.waitForURL(base + "en/download/index.html?preview=1#system-requirements");
        await page.locator("#site-language").selectOption("ja");
        await page.waitForURL(base + "ja/download/index.html?preview=1#system-requirements");
        assert.equal(await page.evaluate(() => localStorage.getItem("reliefos.ui.language")), "ja");
    });
    await check("homepage restores language and explicit document links retain their language", async () => {
        await visit(page, "index.html");
        await page.waitForURL(base + "ja/index.html");
        await page.locator("nav.site a").last().click();
        await page.waitForURL(base + "docs/ja/index.html");
        await page.locator(".body a").first().click();
        await page.waitForURL(base + "docs/reliefos/ja/index.html");
        await visit(page, "docs/reliefos/admin-guide/installation.html#id1");
        assert.equal(await page.locator("#site-language").inputValue(), "zh-CN");
        await page.locator("#site-language").selectOption("en");
        await page.waitForURL(base + "docs/reliefos/en/admin-guide/installation.html#id1");
    });
    await check("theme follows the system and persists an explicit choice across pages", async () => {
        await visit(page, "download/index.html");
        await page.emulateMedia({colorScheme: "dark"});
        await page.waitForFunction(() => document.documentElement.dataset.theme === "dark");
        assert.equal(await page.locator("body").evaluate(element => getComputedStyle(element).backgroundColor), "rgb(21, 27, 35)");
        await page.locator("#site-theme").selectOption("light");
        await page.reload();
        assert.equal(await page.locator("#site-theme").inputValue(), "light");
        assert.equal(await page.locator("html").getAttribute("data-theme"), "light");
        await visit(page, "docs/reliefnt/process/documentation.html");
        assert.equal(await page.locator("#site-theme").inputValue(), "light");
        await page.locator("#site-theme").selectOption("dark");
        assert.equal(await page.locator(".body").evaluate(element => getComputedStyle(element).backgroundColor), "rgb(21, 27, 35)");
    });
    await check("copy actions write the exact command, checksum and fingerprint", async () => {
        await visit(page, "download/index.html");
        const command = page.locator(".copy-block").first();
        const text = await command.locator("pre").textContent();
        await command.locator("button").click();
        await page.waitForFunction(async expected => await navigator.clipboard.readText() === expected, text);
        const checksum = await page.locator("[data-copy=SHA256]").textContent();
        await page.locator(".copy-inline-button").click();
        await page.waitForFunction(async expected => await navigator.clipboard.readText() === expected, checksum);
        await visit(page, "rpr/index.html");
        const fingerprint = await page.locator("[data-copy=OpenPGP]").textContent();
        await page.locator(".copy-inline-button").click();
        await page.waitForFunction(async expected => await navigator.clipboard.readText() === expected, fingerprint);
    });
    for (const product of ["reliefos", "reliefnt"]) {
        for (const [language, prefix, query] of [
            ["zh-CN", "", product === "reliefos" ? "安装" : "启动"],
            ["en", "en/", product === "reliefos" ? "installation" : "boot"],
            ["ja", "ja/", product === "reliefos" ? "インストール" : "起動"],
        ]) {
            for (const width of [1280, 390, 320]) {
                await check(product + " " + language + " manual layout at " + width, async () => {
                    await page.setViewportSize({width, height: 900});
                    const article = product === "reliefos" ? "admin-guide/installation.html" : "process/documentation.html";
                    await visit(page, "docs/" + product + "/" + prefix + article);
                    assert.equal(await page.locator("#site-language").inputValue(), language);
                    await checkWidth(page, width);
                });
            }
            await check(product + " " + language + " local full-text search", async () => {
                await visit(page, "docs/" + product + "/" + prefix + "process/documentation.html");
                await page.locator(".manual-search").click();
                await page.locator(".body input[name=q]").fill(query);
                await page.locator(".body input[type=submit]").click();
                await page.waitForSelector("#search-results li a", {timeout: 15000});
                const target = await page.locator("#search-results li a").first().getAttribute("href");
                assert(new URL(target, page.url()).pathname.startsWith(new URL(base).pathname
                    + "docs/" + product + "/" + prefix));
                assert.equal(await page.locator("#site-language").inputValue(), language);
            });
        }
    }
    await check("mobile manual contents close after navigating to a section", async () => {
        await page.setViewportSize({width: 390, height: 844});
        await visit(page, "docs/reliefos/admin-guide/installation.html");
        await page.locator(".page-toc summary").click();
        assert.equal(await page.locator(".page-toc").getAttribute("open"), "");
        await page.locator(".page-toc a").first().click();
        assert.equal(await page.locator(".page-toc").getAttribute("open"), null);
        await checkWidth(page, 390);
    });
    await check("restricted storage and clipboard preserve controls and selectable text", async () => {
        const restricted = await browser.newContext();
        await restricted.addInitScript(() => {
            Object.defineProperty(window, "localStorage", {get() {throw new DOMException("blocked", "SecurityError");}});
            Object.defineProperty(navigator, "clipboard", {value: undefined});
        });
        const restrictedPage = await openPage(restricted);
        await visit(restrictedPage, "download/index.html");
        await restrictedPage.locator("#site-theme").selectOption("dark");
        assert.equal(await restrictedPage.locator("html").getAttribute("data-theme"), "dark");
        const command = restrictedPage.locator(".copy-block").first();
        const text = await command.locator("pre").textContent();
        await command.locator("button").click();
        assert.equal(await restrictedPage.evaluate(() => getSelection().toString()), text);
        await restrictedPage.locator("#site-language").selectOption("en");
        await restrictedPage.waitForURL(base + "en/download/index.html");
        await restricted.close();
    });
    await check("static navigation, tables and mobile contents work with JavaScript disabled", async () => {
        const plain = await browser.newContext({javaScriptEnabled: false, viewport: {width: 390, height: 844}});
        const plainPage = await plain.newPage();
        await plainPage.goto(base + "download/index.html");
        assert.equal(await plainPage.locator(".requirements").count(), 2);
        assert.equal(await plainPage.locator("nav.languages a:visible").count(), 3);
        await plainPage.locator("nav.languages a[hreflang=en]").click();
        await plainPage.waitForURL(base + "en/download/index.html");
        await plainPage.goto(base + "docs/reliefos/admin-guide/installation.html");
        assert.equal(await plainPage.locator(".language-switcher a[hreflang]:visible").count(), 3);
        await plainPage.locator(".page-toc summary").click();
        assert.equal(await plainPage.locator(".page-toc").getAttribute("open"), "");
        await plain.close();
    });
    await check("offline file preview retains language navigation and readable content", async () => {
        const offline = await browser.newContext();
        const offlinePage = await openPage(offline);
        await offlinePage.goto(pathToFileURL(resolve(site, "download/index.html")).href);
        await offlinePage.locator("#site-language").selectOption("en");
        await offlinePage.waitForURL(pathToFileURL(resolve(site, "en/download/index.html")).href);
        assert.equal(await offlinePage.locator(".requirements").count(), 2);
        await offline.close();
    });
    await check("desktop and mobile screenshots", async () => {
        await page.setViewportSize({width: 1280, height: 960});
        await visit(page, "download/index.html");
        await page.locator("#site-theme").selectOption("light");
        await page.screenshot({path: resolve(output, "download-desktop-light.png"), fullPage: true});
        await page.locator("#site-theme").selectOption("dark");
        await page.screenshot({path: resolve(output, "download-desktop-dark.png"), fullPage: true});
        await visit(page, "docs/reliefos/admin-guide/installation.html");
        await page.screenshot({path: resolve(output, "documentation-desktop-dark.png")});
        await page.setViewportSize({width: 390, height: 844});
        await visit(page, "download/index.html");
        await page.locator("#site-theme").selectOption("light");
        await page.screenshot({path: resolve(output, "download-mobile-light.png"), fullPage: true});
        await visit(page, "docs/reliefos/admin-guide/installation.html");
        await page.locator(".page-toc summary").click();
        await page.screenshot({path: resolve(output, "documentation-mobile-contents.png")});
        await page.setViewportSize({width: 1280, height: 960});
        await visit(page, "docs/reliefos/search.html?q=" + encodeURIComponent("安装"));
        await page.waitForSelector("#search-results li a");
        await page.waitForFunction(() => document.querySelector("#search-results h2")?.textContent === "搜索结果");
        await page.screenshot({path: resolve(output, "documentation-search-light.png")});
    });
    assert.deepEqual(errors, [], "browser errors or failed local resources");
    await writeFile(resolve(output, "browser-checks.json"), JSON.stringify({checks, errors}, null, 2) + "\n");
    process.stdout.write(checks.length + " browser checks passed\n");
} finally {
    await browser?.close();
    await new Promise(done => server.close(done));
}
