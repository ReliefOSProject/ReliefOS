/* Shared progressive enhancements for the website and independently built manuals. */
(() => {
    "use strict";

    const root = document.documentElement;
    const useBootstrap = root.hasAttribute("data-bs-theme");
    const language = root.lang.replace("_", "-");
    const messages = {
        "zh-CN": {
            language: "语言", theme: "外观", system: "跟随系统",
            light: "浅色", dark: "深色", copy: "复制",
            copyCode: "复制代码", copied: "已复制",
            selected: "已选中",
            copyManually: "内容已选中，请使用系统复制命令",
        },
        en: {
            language: "Language", theme: "Appearance", system: "System",
            light: "Light", dark: "Dark", copy: "Copy",
            copyCode: "Copy code", copied: "Copied",
            selected: "Selected",
            copyManually: "Text selected. Use your system copy command.",
        },
        ja: {
            language: "言語", theme: "表示", system: "システム設定",
            light: "ライト", dark: "ダーク", copy: "コピー",
            copyCode: "コードをコピー", copied: "コピー済み",
            selected: "選択済み",
            copyManually: "選択した内容をシステムのコピー操作でコピーしてください",
        },
    };
    const labels = messages[language] || messages.en;
    const darkMode = window.matchMedia("(prefers-color-scheme: dark)");

    /** Read an optional preference when browser storage is available. */
    function preference(name) {
        try {
            return window.localStorage.getItem("reliefos.ui." + name);
        } catch {
            return null;
        }
    }

    /** Store a user choice while allowing interaction in storage-restricted contexts. */
    function remember(name, value) {
        try {
            window.localStorage.setItem("reliefos.ui." + name, value);
        } catch {
            // The selection still applies to the current page.
        }
    }

    let theme = preference("theme");
    if (!["system", "light", "dark"].includes(theme)) theme = "system";

    /** Apply the selected or system theme before the page content is painted. */
    function applyTheme() {
        const dark = theme === "dark" || (theme === "system" && darkMode.matches);
        const appearance = dark ? "dark" : "light";
        if (useBootstrap) {
            root.dataset.bsTheme = appearance;
        } else {
            root.dataset.theme = appearance;
            root.style.colorScheme = appearance;
        }
    }

    applyTheme();
    darkMode.addEventListener("change", applyTheme);

    /** Navigate to a translated counterpart with the current query and anchor. */
    function translatedURL(link) {
        const target = new URL(link.href, window.location.href);
        target.search = window.location.search;
        target.hash = window.location.hash;
        return target.href;
    }

    /** Add a native, keyboard-accessible select with a visible label. */
    function addSelect(container, id, text, options) {
        const label = document.createElement("label");
        label.className = useBootstrap
            ? "d-inline-flex align-items-center gap-2 small text-body-secondary"
            : "interface-control";
        label.htmlFor = id;
        label.append(document.createTextNode(text));
        const select = document.createElement("select");
        select.id = id;
        if (useBootstrap) select.className = "form-select form-select-sm w-auto";
        for (const [value, name] of options) {
            const option = document.createElement("option");
            option.value = value;
            option.textContent = name;
            select.append(option);
        }
        label.append(select);
        container.append(label);
        return select;
    }

    /** Enhance existing language links and keep translated document URLs authoritative. */
    function enhanceNavigation() {
        const navigation = document.querySelector(".languages, .language-switcher");
        if (!navigation) return;
        const links = Array.from(navigation.querySelectorAll("a[hreflang]"));
        const saved = links.find(link => link.hreflang === preference("language"));
        if (navigation.dataset.languageEntry === "true" && saved && saved.hreflang !== language) {
            window.location.replace(translatedURL(saved));
            return;
        }
        if (!useBootstrap) navigation.classList.add("interface-toolbar");
        const select = addSelect(navigation, "site-language", labels.language,
            links.map(link => [link.hreflang, link.textContent.trim()]));
        select.value = language;
        select.addEventListener("change", () => {
            const link = links.find(item => item.hreflang === select.value);
            if (!link) return;
            remember("language", link.hreflang);
            window.location.assign(translatedURL(link));
        });
        for (const link of links) link.hidden = true;
        const appearance = addSelect(navigation, "site-theme", labels.theme,
            ["system", "light", "dark"].map(value => [value, labels[value]]));
        appearance.value = theme;
        appearance.addEventListener("change", () => {
            theme = appearance.value;
            remember("theme", theme);
            applyTheme();
        });
        const search = navigation.querySelector(".manual-search");
        if (search) navigation.append(search);
    }

    /** Add copy actions that retain the original selectable code and checksum text. */
    function enhanceCopying() {
        const status = document.createElement("span");
        status.className = useBootstrap ? "visually-hidden" : "interface-status";
        status.setAttribute("role", "status");
        document.body.append(status);
        for (const target of document.querySelectorAll("pre, [data-copy]")) {
            const content = target.cloneNode(true);
            for (const number of content.querySelectorAll(".linenos")) number.remove();
            const text = content.textContent;
            const button = document.createElement("button");
            button.type = "button";
            button.className = useBootstrap ? "btn btn-outline-secondary btn-sm" : "copy-button";
            button.textContent = labels.copy;
            button.setAttribute("aria-label", target.dataset.copy
                ? labels.copy + " " + target.dataset.copy : labels.copyCode);
            if (target.tagName === "PRE") {
                const wrapper = document.createElement("div");
                target.before(wrapper);
                if (useBootstrap) {
                    wrapper.className = "d-flex justify-content-between align-items-center gap-2 border rounded bg-body-tertiary p-2 mb-3";
                    target.classList.add("m-0");
                    button.classList.add("flex-shrink-0");
                    wrapper.append(target, button);
                } else {
                    wrapper.className = "copy-block";
                    wrapper.append(button, target);
                }
            } else {
                button.classList.add(useBootstrap ? "ms-2" : "copy-inline-button");
                target.after(button);
            }
            let reset;
            button.addEventListener("click", async () => {
                window.clearTimeout(reset);
                button.disabled = true;
                button.removeAttribute("title");
                status.textContent = "";
                try {
                    await navigator.clipboard.writeText(text);
                    button.textContent = labels.copied;
                    status.textContent = labels.copied;
                } catch {
                    target.tabIndex = -1;
                    target.focus({preventScroll: true});
                    const selection = window.getSelection();
                    const range = document.createRange();
                    range.selectNodeContents(target);
                    selection.removeAllRanges();
                    selection.addRange(range);
                    button.textContent = labels.selected;
                    button.title = labels.copyManually;
                    status.textContent = labels.copyManually;
                } finally {
                    button.disabled = false;
                    reset = window.setTimeout(() => { button.textContent = labels.copy; }, 2000);
                }
            });
        }
    }

    /** Install controls after the static document is ready. */
    function enhancePage() {
        const toggle = document.querySelector(".navbar-toggler");
        if (useBootstrap && window.bootstrap && toggle) {
            document.getElementById(toggle.getAttribute("aria-controls")).classList.add("collapse");
            toggle.hidden = false;
        }
        enhanceNavigation();
        enhanceCopying();
        for (const link of document.querySelectorAll(".page-toc a")) {
            link.addEventListener("click", () => { link.closest("details").open = false; });
        }
    }

    if (document.readyState === "loading") {
        document.addEventListener("DOMContentLoaded", enhancePage, {once: true});
    } else {
        enhancePage();
    }
})();
