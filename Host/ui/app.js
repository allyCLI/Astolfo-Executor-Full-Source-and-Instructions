"use strict";

const $ = selector => document.querySelector(selector);
const webview = window.chrome && window.chrome.webview;
const send = message => {
    if (!webview || !message || typeof message !== "object" || typeof message.cmd !== "string") return false;
    webview.postMessage(message);
    return true;
};
const greeting = `
        .o888o.          .ooooo.     ooooooooooooo      .oooooo.       ooooo           oooooooooooo      .oooooo.
       888' \`888        d88'   \`8    8'   888   \`8     d8P'  \`Y8b      \`888'           \`888'     \`8     d8P'  \`Y8b
      888     888       Y88bo.            888         888      888      888             888            888      888
      888ooooo888        \`"Y8888o.        888         888      888      888             888oooo8       888      888
      888     888            \`"Y88b       888         888      888      888             888    "       888      888
     o888o   o888o      oo     .d8P       888         \`88b    d88'      888       o     888            \`88b    d88'
    o88888o o88888o     8""88888P'       o888o         \`Y8bood8P'      o888ooooood8    o888o            \`Y8bood8P'

  . . . . . . . . . . . . . . . . . . [  discord.gg/haM5KSREFv  ] . . . . . . . . . . . . . . . . . . . . . . . . . . . . . . . .
`;
const output = $(".terminal");
const split = $(".resizeable-panel-group");
const handle = $(".resizeable-panel-resize-handle");
const outputHeader = $(".console .title-bar");
const workspace = $(".workspace-content");
const search = $(".search-input");
const tabBar = $(".tab-bar");
const template = $(".tab");
const addButton = $("#new-tab");
const mode = $(".tab-dropdown-button");
const menu = $("#menu");
const loginScreen = $("#login-screen");
const loginForm = $("#login-form");
const licenseInput = $("#license-input");
const inviteInput = $("#invite-input");
const rememberInput = $("#remember-input");
const loginStatus = $("#login-status");
const loginSubmit = $("#login-submit");
const licenseDetail = $("#license-detail");
const closeDialog = $("#close-dialog-backdrop");
const dialogCancel = $("#dialog-cancel");
const dialogConfirm = $("#dialog-confirm");
const settingsButton = $("#settings-button");
const settingsBackdrop = $("#settings-backdrop");
const settingsClose = $("#settings-close");
const settingMotion = $("#setting-motion");
const settingConfirmClose = $("#setting-confirm-close");
const settingAutoAttach = $("#setting-auto-attach");
const settingMultiInstance = $("#setting-multi-instance");
const settingDiscordRpc = $("#setting-discord-rpc");
const settingRpcTab = $("#setting-rpc-tab");
const settingMinimap = $("#setting-minimap");
const settingCompactTabs = $("#setting-compact-tabs");
const resetDeviceButton = $("#reset-device");
const mcpCopyConfigButton = $("#mcp-copy-config");
const mcpStatus = $("#mcp-status");
const executeButton = document.querySelector('[data-action="execute"]');
const clearButton = document.querySelector('[data-action="clear"]');
const openButton = document.querySelector('[data-action="open"]');
const saveButton = document.querySelector('[data-action="save"]');
const clearOutputButton = $("#clear-output");
template.remove();

let setMinimap = () => {};
const settingsState = {motion: true, confirmClose: true, minimap: true, compactTabs: false, multiInstance: false, discordRpc: true, rpcTab: true};
try {
    const savedSettings = JSON.parse(localStorage.getItem("astolfo.settings") || "{}");
    for (const key of Object.keys(settingsState)) {
        if (typeof savedSettings[key] === "boolean") settingsState[key] = savedSettings[key];
    }
} catch (_) {}
function applySettings() {
    settingMotion.checked = settingsState.motion;
    settingConfirmClose.checked = settingsState.confirmClose;
    settingMultiInstance.checked = settingsState.multiInstance;
    settingDiscordRpc.checked = settingsState.discordRpc;
    settingRpcTab.checked = settingsState.rpcTab;
    settingMinimap.checked = settingsState.minimap;
    settingCompactTabs.checked = settingsState.compactTabs;
    document.documentElement.classList.toggle("motion-off", !settingsState.motion);
    document.documentElement.classList.toggle("compact-tabs", settingsState.compactTabs);
    setMinimap(settingsState.minimap);
    try { localStorage.setItem("astolfo.settings", JSON.stringify(settingsState)); } catch (_) {}
}
// Auto-attach lives in the host: off by default, echoed back on every state.
let autoAttach = false;
function renderAutoAttach(enabled) {
    autoAttach = Boolean(enabled);
    settingAutoAttach.checked = autoAttach;
}
settingAutoAttach.onchange = () => {
    const requested = settingAutoAttach.checked;
    // The host is authoritative. Restore the last confirmed value until its
    // auto event arrives instead of persisting a browser-side guess.
    settingAutoAttach.checked = autoAttach;
    send({cmd: "auto", enabled: requested});
};
renderAutoAttach(false);
function updateSetting(key, value) {
    settingsState[key] = value;
    applySettings();
}
function syncHostSettings() {
    send({cmd: "multiInstance", enabled: settingsState.multiInstance});
    send({cmd: "discordRpc", enabled: settingsState.discordRpc});
    send({cmd: "rpcTab", enabled: settingsState.rpcTab});
}
settingMotion.onchange = () => updateSetting("motion", settingMotion.checked);
settingConfirmClose.onchange = () => updateSetting("confirmClose", settingConfirmClose.checked);
settingMinimap.onchange = () => updateSetting("minimap", settingMinimap.checked);
settingCompactTabs.onchange = () => updateSetting("compactTabs", settingCompactTabs.checked);
settingMultiInstance.onchange = () => {
    updateSetting("multiInstance", settingMultiInstance.checked);
    send({cmd: "multiInstance", enabled: settingMultiInstance.checked});
};
settingDiscordRpc.onchange = () => {
    updateSetting("discordRpc", settingDiscordRpc.checked);
    send({cmd: "discordRpc", enabled: settingDiscordRpc.checked});
};
settingRpcTab.onchange = () => {
    updateSetting("rpcTab", settingRpcTab.checked);
    send({cmd: "rpcTab", enabled: settingRpcTab.checked});
};
applySettings();

let unlocked = false;
let awaitingLicense = false;
function unlock() {
    if (unlocked) return;
    unlocked = true;
    awaitingLicense = false;
    loginStatus.textContent = "";
    loginScreen.hidden = true;
    loginScreen.setAttribute("aria-hidden", "true");
    document.dispatchEvent(new Event("login-unlocked"));
}
// License persistence belongs to the host because the module reads the host's
// app-data file. Never mirror the key into WebView localStorage.
loginForm.onsubmit = event => {
    event.preventDefault();
    const license = licenseInput.value.trim();
    const invite = inviteInput.value.trim();
    if (!license) {
        loginStatus.textContent = "Enter your license key.";
        licenseInput.focus();
        return;
    }
    if (!invite) {
        loginStatus.textContent = "Enter your invite code.";
        inviteInput.focus();
        return;
    }
    loginStatus.textContent = "Checking license…";
    loginSubmit.disabled = true;
    awaitingLicense = true;
    if (!send({cmd: "licenseKey", key: license, invite})) {
        awaitingLicense = false;
        loginSubmit.disabled = false;
        loginStatus.textContent = "Host bridge is unavailable.";
    }
};
for (const input of [licenseInput, inviteInput]) input.oninput = () => { loginStatus.textContent = ""; };

function press(element, action) {
    element.onclick = action;
    element.onkeydown = event => {
        if (event.target !== element || !["Enter", " "].includes(event.key)) return;
        event.preventDefault();
        action(event);
    };
}

let dirty = false;
function closeWindow() {
    if (settingsState.confirmClose && dirty) showCloseDialog();
    else send({cmd: "close"});
}
$("#minimize").closest(".control").onclick = () => send({cmd: "minimize"});
$("#close").closest(".control").onclick = closeWindow;
$("#caption").addEventListener("mousedown", event => {
    if (event.target.closest("button, input, a, textarea")) return;
    send({cmd: "drag"});
});

let dialogReturnFocus = null;
function showCloseDialog() {
    if (!closeDialog.hidden) return;
    dialogReturnFocus = document.activeElement;
    closeDialog.hidden = false;
    dialogCancel.focus();
}
function hideCloseDialog() {
    closeDialog.hidden = true;
    if (dialogReturnFocus && typeof dialogReturnFocus.focus === "function") dialogReturnFocus.focus();
}
dialogCancel.onclick = hideCloseDialog;
dialogConfirm.onclick = () => {
    hideCloseDialog();
    send({cmd: "close"});
};
document.addEventListener("keydown", event => {
    if (event.key === "Escape" && !closeDialog.hidden) {
        event.preventDefault();
        hideCloseDialog();
    }
    if (event.key === "Escape" && !settingsBackdrop.hidden) {
        event.preventDefault();
        hideSettings();
    }
});

let settingsReturnFocus = null;
function showSettings() {
    settingsReturnFocus = document.activeElement;
    settingsBackdrop.hidden = false;
    settingsButton.setAttribute("aria-expanded", "true");
    settingsClose.focus();
}
function hideSettings() {
    settingsBackdrop.hidden = true;
    settingsButton.setAttribute("aria-expanded", "false");
    if (settingsReturnFocus && typeof settingsReturnFocus.focus === "function") settingsReturnFocus.focus();
}
settingsButton.onclick = showSettings;
settingsClose.onclick = hideSettings;
settingsBackdrop.onclick = event => { if (event.target === settingsBackdrop) hideSettings(); };
if (resetDeviceButton) {
    resetDeviceButton.onclick = () => {
        if (!window.confirm("Reset the license device binding? If the service does not provide reset, contact support.")) return;
        resetDeviceButton.disabled = true;
        send({cmd: "resetDevice"});
    };
}
if (mcpCopyConfigButton) {
    mcpCopyConfigButton.onclick = () => {
        mcpCopyConfigButton.disabled = true;
        mcpStatus.textContent = "Preparing MCP config…";
        send({cmd: "mcpConfig"});
    };
}

function log(text, bad = false) {
    const line = document.createElement("div");
    line.textContent = text;
    if (bad) line.style.color = "#e08a8a";
    output.append(line);
    if (output.childElementCount > 150) output.firstChild.remove();
    output.scrollTop = output.scrollHeight;
}

let bannerShown = false;
function showBanner() {
    if (bannerShown) return;
    bannerShown = true;
    const art = document.createElement("div");
    art.textContent = greeting;
    art.style.whiteSpace = "pre";
    art.style.fontSize = "10px";
    art.style.lineHeight = "10px";
    output.append(art);
    output.scrollTop = output.scrollHeight;
}

if (clearOutputButton) {
    clearOutputButton.onclick = event => {
        // The Output header collapses the panel on click, so the clear button
        // must not bubble its press into that handler.
        event.stopPropagation();
        output.replaceChildren();
        bannerShown = false;
    };
    clearOutputButton.onkeydown = event => event.stopPropagation();
}

function setBridge(ready, text) {
    if (ready) showBanner();
    bridgeReady = Boolean(ready);
    const state = ready ? "online" : "offline";
    const label = document.querySelector(".status-text");
    if (label) label.textContent = state;
    const status = document.querySelector(".connection-status");
    if (status) {
        status.classList.toggle("online", ready);
        status.classList.toggle("offline", !ready);
        status.setAttribute("aria-label", state);
        status.title = ready
            ? (text || "Astolfo bridge: online")
            : "Astolfo bridge: offline";
    }
    updateAttachState();
}

let bridgeReady = false;
let toolMode = "emulator";
let emulatorReady = false;
let emulatorReadiness = "Not checked";
let emulatorPid = 0;
let emulatorStatus = "";
const modeNames = {
    patcher: "Hyperion Patcher",
    solara: "Solara",
    emulator: "Hyperion Emulator"
};
const disabledModes = new Set(["patcher"]);
function applyToolMode(mode, announce = false) {
    if (!modeNames[mode] || disabledModes.has(mode)) return;
    toolMode = mode;
    const label = $("#mode-label");
    if (label) label.textContent = modeNames[mode];
    for (const option of document.querySelectorAll("[data-tool-mode]")) {
        const id = option.dataset.toolMode;
        const disabled = disabledModes.has(id);
        const active = id === mode;
        option.disabled = disabled;
        option.setAttribute("aria-disabled", String(disabled));
        option.dataset.status = active ? "active" : "idle";
        option.setAttribute("aria-pressed", String(active));
        const state = option.querySelector(".mode-state");
        if (state) {
            if (active) state.textContent = "Active";
            else if (disabled) state.textContent = "Disabled";
            else if (id === "emulator") state.textContent = emulatorReady ? "Ready" : "Unavailable";
            else state.textContent = "Ready";
        }
        if (disabled) {
            option.title = "Hyperion Patcher is temporarily disabled in this build.";
        } else if (id === "solara") {
            option.title = "Live-attach Astolfo Module to a running Roblox client (Solara method).";
        } else if (id === "emulator") {
            option.title = emulatorReady
                ? "Launch Roblox through the puhh Hyperion emulator with Astolfo Module."
                : "Hyperion Emulator unavailable: " + emulatorReadiness;
        }
    }
    updateAttachState();
    if (announce) log("Tool mode: " + modeNames[mode]);
}
function updateAttachState() {
    const attach = $("#attach");
    if (!attach) return;
    const solara = toolMode === "solara";
    if (attach.dataset.state !== "busy") {
        attach.dataset.state = bridgeReady ? "attached" : "offline";
    }
    if (solara) {
        attach.style.opacity = "1";
        attach.setAttribute("aria-label", bridgeReady ? "Attached" : "Inject with Solara");
        attach.title = bridgeReady
            ? "Astolfo Module is attached through Solara mode"
            : "Inject Astolfo Module into the running Roblox client (Solara method)";
        return;
    }
    attach.style.opacity = emulatorReady ? "1" : "0.5";
    attach.setAttribute("aria-label", "Launch Hyperion Emulator");
    attach.title = emulatorReady
        ? "Launch Roblox with Hyperion Emulator (puhh + Astolfo Module)"
        : "Hyperion Emulator unavailable: " + emulatorReadiness;
}
const attachButton = $("#attach");
if (attachButton) {
    attachButton.style.cursor = "pointer";
    attachButton.onclick = () => {
        if (attachButton.dataset.state === "busy") return;
        if (toolMode === "solara") {
            attachButton.dataset.state = "busy";
            attachButton.setAttribute("aria-label", "Injecting");
            attachButton.title = "Injecting Astolfo Module (Solara mode)...";
            log("Injecting Astolfo Module into the running Roblox client (Solara mode)...");
            send({cmd: "inject"});
            return;
        }
        if (!emulatorReady) {
            log("Hyperion Emulator is unavailable: " + emulatorReadiness, true);
            return;
        }
        attachButton.dataset.state = "busy";
        attachButton.setAttribute("aria-label", "Launching");
        attachButton.title = "Launching Hyperion Emulator...";
        log("Launching Hyperion Emulator (puhh + Astolfo Module)...");
        send({cmd: "emulatorLaunch"});
    };
}

let handleOpenResult = () => {};
let handleSaveResult = () => {};
function handleHost(message) {
    if (!message || typeof message !== "object") return;
    switch (message.cmd) {
        case "bridgeStatus":
            setBridge(Boolean(message.ready), message.message || "");
            if (typeof message.auto === "boolean") renderAutoAttach(message.auto);
            if (typeof message.multiInstance === "boolean") {
                settingsState.multiInstance = message.multiInstance;
                settingMultiInstance.checked = message.multiInstance;
            }
            if (typeof message.emulatorReady === "boolean") emulatorReady = message.emulatorReady;
            if (typeof message.emulatorReadiness === "string" && message.emulatorReadiness) emulatorReadiness = message.emulatorReadiness;
            if (Number.isInteger(message.emulatorPid)) emulatorPid = message.emulatorPid;
            if (typeof message.emulatorStatus === "string") emulatorStatus = message.emulatorStatus;
            applyToolMode(typeof message.mode === "string" && modeNames[message.mode] ? message.mode : toolMode, false);
            syncHostSettings();
            break;
        case "toolMode":
            if (message.ok) {
                if (typeof message.emulatorReady === "boolean") emulatorReady = message.emulatorReady;
                if (typeof message.emulatorReadiness === "string" && message.emulatorReadiness) emulatorReadiness = message.emulatorReadiness;
                applyToolMode(message.mode, false);
            } else if (message.message) {
                log(message.message, true);
            }
            break;
        case "emulatorResult": {
            const button = $("#attach");
            if (button) {
                button.dataset.state = "offline";
                button.setAttribute("aria-label", "Launch Hyperion Emulator");
                updateAttachState();
            }
            if (message.ok && Number.isInteger(message.pid)) emulatorPid = message.pid;
            if (typeof message.status === "string") emulatorStatus = message.status;
            log(message.message || (message.ok ? "Hyperion Emulator launched." : "Hyperion Emulator launch failed."), !message.ok);
            break;
        }
        case "license": {
            // The settings panel shows the host's own wording ("Licensed until
            // 2036-12-14 09:19") so the expiry is readable instead of a bare
            // status flag or a stray number.
            const note = String(message.message || (message.ok ? "Licensed" : "License rejected.")).trim();
            if (licenseDetail && licenseDetail.textContent !== note) licenseDetail.textContent = note;
            if (message.ok) {
                if (!unlocked) {
                    unlock();
                }
            } else if (awaitingLicense || !unlocked) {
                awaitingLicense = false;
                loginSubmit.disabled = false;
                loginStatus.textContent = note;
            }
            break;
        }
        case "deviceReset": {
            if (resetDeviceButton) resetDeviceButton.disabled = false;
            const note = String(message.message || "Device reset failed.").trim();
            log("Reset device: " + note, !message.ok);
            if (!message.ok) window.alert(note);
            break;
        }
        case "mcpConfig":
            if (mcpCopyConfigButton) mcpCopyConfigButton.disabled = false;
            if (mcpStatus) mcpStatus.textContent = message.ok
                ? (message.message || "Config copied to clipboard.")
                : (message.message || "MCP config could not be prepared.");
            break;
        case "auto":
            renderAutoAttach(message.enabled);
            break;
        case "multiInstance":
            settingsState.multiInstance = Boolean(message.enabled);
            settingMultiInstance.checked = settingsState.multiInstance;
            break;
        case "rpc":
            if (typeof message.enabled === "boolean") {
                settingsState.discordRpc = message.enabled;
                settingDiscordRpc.checked = message.enabled;
            }
            if (typeof message.showTab === "boolean") {
                settingsState.rpcTab = message.showTab;
                settingRpcTab.checked = message.showTab;
            }
            break;
        case "injectResult": {
            const button = $("#attach");
            if (button) {
                // A click puts the button in the busy state; the poll that
                // follows owns it again once the answer arrives either way.
                button.dataset.state = message.ok ? "attached" : "offline";
                button.setAttribute("aria-label", message.ok ? "Attached" : "Offline");
                updateAttachState();
            }
            log(message.message || (message.ok
                ? (toolMode === "patcher" ? "Hyperion Patcher completed." : "Astolfo Module injected.")
                : (toolMode === "patcher" ? "Hyperion Patcher failed." : "Inject failed.")), !message.ok);
            break;
        }
        case "executionResult":
            if (!message.ok) {
                String(message.message || "Execution failed.").split("\n").filter(Boolean).forEach(line => log(line, true));
            }
            break;
        case "executionLog":
            log(message.text || "", !message.ok);
            break;
        case "autoExecute":
            if (message.text) log(message.text, !message.ok);
            else if (message.message) log("Auto-Execute: " + message.message, !message.ok);
            break;
        case "policy":
            if (!message.ok) log(message.message || "Release policy blocked the action.", true);
            break;
        case "hostError":
            log(message.message || "Host error.", true);
            break;
        case "testLog":
            log(message.text || "", !message.ok);
            break;
        case "testDone":
            String(message.message || "").split("\n").filter(Boolean).forEach(line => log(line, !message.ok));
            break;
        case "openResult":
            handleOpenResult(message);
            break;
        case "saveResult":
            handleSaveResult(message);
            break;
    }
}
if (webview) webview.addEventListener("message", event => handleHost(event.data));

function collapse(value) {
    split.classList.toggle("collapsed", value);
    outputHeader.setAttribute("aria-expanded", String(!value));
    $(".console [data-chevron]").dataset.state = value ? "closed" : "open";
    handle.setAttribute("aria-valuenow", value ? "100" : String(ratio));
    handle.setAttribute("aria-valuemax", value ? "100" : "88");
}

let ratio = 70;
function resize(percent) {
    ratio = Math.max(30, Math.min(88, Math.round(percent)));
    collapse(false);
    split.style.setProperty("--editor", ratio);
}
press(outputHeader, () => collapse(!split.classList.contains("collapsed")));
handle.onpointerdown = event => {
    if (event.button === 0) handle.setPointerCapture(event.pointerId);
};
handle.onpointermove = event => {
    if (!handle.hasPointerCapture(event.pointerId)) return;
    const rect = split.getBoundingClientRect();
    resize(100 * (event.clientY - rect.top - 3) / (rect.height - 6));
};
handle.onkeydown = event => {
    if (event.key === "ArrowUp") resize(ratio - 2);
    else if (event.key === "ArrowDown") resize(ratio + 2);
    else if (event.key === "Enter") outputHeader.click();
    else return;
    event.preventDefault();
};

function showMenu(open) {
    const rect = mode.getBoundingClientRect();
    mode.dataset.state = open ? "open" : "closed";
    mode.setAttribute("aria-expanded", String(open));
    menu.hidden = !open;
    menu.style.left = rect.left + "px";
    menu.style.top = rect.bottom + 6 + "px";
    if (open) $("#mode-emulator").focus();
}
mode.onclick = () => showMenu(menu.hidden);
document.addEventListener("pointerdown", event => {
    if (!menu.hidden && !mode.contains(event.target) && !menu.contains(event.target)) showMenu(false);
});
menu.onclick = () => showMenu(false);

// Tool modes: Hyperion Emulator (puhh staging directory launched by the host),
// Solara (live attach to a running Roblox client) and Hyperion Patcher
// (disabled in this build until the c1f9d0 table is done).
for (const option of document.querySelectorAll("[data-tool-mode]")) {
    const id = option.dataset.toolMode;
    const disabled = disabledModes.has(id);
    option.disabled = disabled;
    option.setAttribute("aria-disabled", String(disabled));
    if (disabled) {
        option.dataset.status = "disabled";
        option.title = "Hyperion Patcher is temporarily disabled in this build.";
        const state = option.querySelector(".mode-state");
        if (state) state.textContent = "Disabled";
        option.onclick = event => {
            event.preventDefault();
            event.stopPropagation();
        };
        continue;
    }
    option.onclick = event => {
        event.stopPropagation();
        const mode = option.dataset.toolMode;
        if (!modeNames[mode] || disabledModes.has(mode)) return;
        if (mode !== toolMode) {
            applyToolMode(mode, true);
            send({cmd: "setMode", mode});
        }
        showMenu(false);
    };
}
applyToolMode("emulator", false);
document.addEventListener("keydown", event => {
    if (event.key === "Escape" && !menu.hidden) {
        showMenu(false);
        mode.focus();
    }
});

const workspaceHeader = $(".script-list-section-header");
press(workspaceHeader, () => {
    workspace.hidden = !workspace.hidden;
    workspaceHeader.parentElement.dataset.state = workspace.hidden ? "open" : "closed";
    workspaceHeader.setAttribute("aria-expanded", String(!workspace.hidden));
});
$(".ScrollAreaViewport").onwheel = event => {
    if (event.deltaY) event.currentTarget.scrollLeft += event.deltaY;
};

require.config({paths: {vs: "/vs"}});
require(["vs/editor/editor.main"], () => {
    const tabs = [];
    let active = null;
    let untitled = 0;
    monaco.editor.defineTheme("astolfo-dark", {
        base: "vs-dark",
        inherit: true,
        colors: {
            "editor.background": "#191818",
            "editorGutter.background": "#191818",
            "editorLineNumber.foreground": "#666666",
            "editorLineNumber.activeForeground": "#c5c5c5",
            "editorLineHighlightBackground": "#202020",
            "editorCursor.foreground": "#d5d5d5",
            "editor.selectionBackground": "#3b3b3b",
            "editor.inactiveSelectionBackground": "#303030",
            "editorIndentGuide.background1": "#2a2a2a",
            "editorIndentGuide.activeBackground1": "#4a4a4a",
            "editorWhitespace.foreground": "#2a2a2a",
            "minimap.background": "#151515",
            "scrollbarSlider.background": "#42404099",
            "scrollbarSlider.hoverBackground": "#6a6a6a99"
        },
        rules: [
            {token: "comment", foreground: "5d9b72"},
            {token: "string", foreground: "b7d88a"},
            {token: "keyword", foreground: "9bc9ff"},
            {token: "number", foreground: "e8b67d"}
        ]
    });
    const editor = monaco.editor.create($("#editor"), {
        model: null,
        theme: "astolfo-dark",
        automaticLayout: true,
        fontFamily: "Consolas, 'Courier New', monospace",
        fontSize: 14,
        lineHeight: 19,
        renderLineHighlight: "line",
        overviewRulerBorder: false,
        hideCursorInOverviewRuler: true,
        minimap: {enabled: true},
        scrollBeyondLastLine: false,
        links: false,
        dropIntoEditor: {enabled: false},
        ariaLabel: "Editor content"
    });
    setMinimap = enabled => editor.updateOptions({minimap: {enabled}});
    setMinimap(settingsState.minimap);
    document.addEventListener("login-unlocked", () => editor.focus(), {once: true});

    function refreshFiles() {
        const query = search.value.trim().toLowerCase();
        workspace.replaceChildren();
        for (const tab of tabs) {
            if (!tab.file || !tab.name.toLowerCase().includes(query)) continue;
            const item = document.createElement("button");
            item.className = "script-list-item-container";
            item.classList.toggle("selected", tab === active);
            const label = document.createElement("span");
            label.textContent = tab.name;
            label.className = "script-list-item";
            item.append(label);
            item.title = tab.name;
            item.onclick = () => activate(tab);
            workspace.append(item);
        }
    }
    search.oninput = refreshFiles;

    function modified(tab) {
        return tab.model.getAlternativeVersionId() !== tab.saved;
    }

    function update(tab) {
        tab.element.classList.toggle("dirty", modified(tab));
        dirty = tabs.some(modified);
        $("#editor").classList.toggle("welcome", active?.welcome && !modified(active));
    }

    function activate(tab, focus = true) {
        if (active) {
            active.state = editor.saveViewState();
            active.element.dataset.active = "false";
        }
        active = tab;
        tab.element.dataset.active = "true";
        editor.setModel(tab.model);
        send({cmd: "tabTitle", title: tab.name});
        if (tab.state) editor.restoreViewState(tab.state);
        tab.element.scrollIntoView({block: "nearest", inline: "nearest"});
        if (focus) editor.focus();
        refreshFiles();
        update(tab);
    }

    function close(tab) {
        if (modified(tab) && !confirm("Discard changes to " + tab.name + "?")) return;
        const index = tabs.indexOf(tab);
        if (index < 0) return;
        tabs.splice(index, 1);
        tab.element.remove();
        if (tab === active) {
            active = null;
            if (tabs.length) activate(tabs[Math.min(index, tabs.length - 1)]);
            else create();
        } else {
            refreshFiles();
            update(active);
        }
        tab.model.dispose();
    }

    function create(fileName = "", text = "", welcome = false) {
        const name = fileName || (++untitled === 1 ? "Untitled Tab" : "Untitled Tab " + untitled);
        const model = monaco.editor.createModel(text, "lua");
        const element = template.cloneNode(true);
        const tab = {name, model, element, file: Boolean(fileName), welcome, saved: model.getAlternativeVersionId()};
        tabs.push(tab);
        element.querySelector(".tab-title").textContent = name;
        element.title = name;
        tabBar.insertBefore(element, addButton);
        press(element, () => activate(tab));
        element.querySelector("button").onclick = event => {
            event.stopPropagation();
            close(tab);
        };
        element.onauxclick = event => { if (event.button === 1) close(tab); };
        model.onDidChangeContent(() => update(tab));
        activate(tab, !welcome);
    }
    press(addButton, () => create());

    let pendingSave = null;
    function open() {
        send({cmd: "open"});
    }

    function save() {
        const tab = active;
        if (!tab) return;
        if (pendingSave) {
            return;
        }
        const version = tab.model.getAlternativeVersionId();
        const data = tab.model.getValue();
        pendingSave = {tab, version, name: tab.file ? tab.name : "untitled.lua"};
        if (!send({cmd: "save", name: pendingSave.name, content: data})) {
            pendingSave = null;
        }
    }

    handleOpenResult = message => {
        if (!message.ok) {
            return;
        }
        const name = typeof message.name === "string" && message.name ? message.name : "untitled.lua";
        const content = typeof message.content === "string" ? message.content : "";
        if (new Blob([content]).size > 8 * 1024 * 1024) {
            return;
        }
        create(name, content);
    };

    handleSaveResult = message => {
        const request = pendingSave;
        pendingSave = null;
        if (!message.ok) {
            return;
        }
        if (!request || !tabs.includes(request.tab)) {
            return;
        }
        const tab = request.tab;
        const name = typeof message.name === "string" && message.name ? message.name : request.name;
        tab.name = name;
        tab.file = true;
        tab.element.title = name;
        tab.element.querySelector(".tab-title").textContent = name;
        const unchanged = tab.model.getAlternativeVersionId() === request.version;
        if (unchanged) tab.saved = request.version;
        update(tab);
        refreshFiles();
    };

    executeButton.disabled = false;
    executeButton.onclick = execute;
    clearButton.onclick = () => {
        if (!active || active.model.isDisposed()) return;
        editor.pushUndoStop();
        editor.executeEdits("clear", [{range: active.model.getFullModelRange(), text: ""}]);
        editor.pushUndoStop();
        editor.focus();
    };
    openButton.onclick = open;
    saveButton.onclick = save;
    function execute() {
        const tab = active;
        if (!tab || tab.model.isDisposed()) return;
        const script = tab.model.getValue();
        if (!script.trim()) {
            return;
        }
        if (!send({cmd: "execute", script})) {
            log("Host bridge is unavailable.", true);
        }
    }
    $("#new").onclick = () => create();
    $("#open").onclick = open;
    $("#save").onclick = save;
    $("#toggle").onclick = () => outputHeader.click();
    document.addEventListener("keydown", event => {
        if (event.ctrlKey && event.key === "Enter") {
            event.preventDefault();
            execute();
            return;
        }
        if (!event.ctrlKey || event.altKey || event.shiftKey) return;
        const action = {s: save, o: open, n: () => create(), w: () => close(active)}[event.key.toLowerCase()];
        if (action) {
            event.preventDefault();
            action();
        }
    }, true);

    create("", greeting, true);
    Promise.all([document.fonts.ready, monaco.editor.colorize(greeting, "lua", {})])
        .then(() => requestAnimationFrame(() => send({cmd: "ready"})));
}, () => {});

send({cmd: "ready"});
setInterval(() => {
    if (!document.hidden) send({cmd: "ready"});
}, 5000);
