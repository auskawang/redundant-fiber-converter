"use strict";
const el = (id) => document.getElementById(id);
const palette = {grid:"#304159", text:"#b8cbe0", trace:"#5de4c7", limit:"#ffbf69"};
const data = new Map(), limits = new Map(), alarms = new Map();
const plot = {left:70, right:505, top:17, bottom:158};
const rails = [];
let last = null, alertKey = null, pausedAt = null;
let latest = null, frozen = null, pausedSample = null;

function autoDomain(values, includeZero, resolution) {
    const min = Math.min(...values), max = Math.max(...values);
    let low = includeZero ? Math.min(min, 0) : min;
    let high = includeZero ? Math.max(max, 0) : max;
    const mid = (low + high) / 2;
    const span = Math.max(high - low, 3 * resolution);
    low = mid - span * .58;
    high = mid + span * .58;
    return [low, high];
}

function resolutionFor(metric) {
    if (metric.endsWith("current (mA)")) return .25;
    if (metric.endsWith("power (mW)")) return .1;
    if (metric.endsWith("INA bus (V)")) return .0016;
    const rail = latest?.adc.find(([name]) => metric === name + " rail (V)");
    const scale = rail && rail[2] ? rail[3] / rail[2] : 1;
    return (latest?.reference ?? 1.796) / 255 * scale;
}


function svgNode(svg, kind, attrs, caption) {
    const node = document.createElementNS("http://www.w3.org/2000/svg", kind);
    for (const [key, value] of Object.entries(attrs)) node.setAttribute(key, value);
    if (caption !== undefined) node.textContent = caption;
    svg.append(node);
    return node;
}

function addRail(name, hasIna) {
    const card = document.createElement("article");
    card.className = "panel rail-card";
    card.innerHTML = `
        <div class="rail-heading"><h3></h3><output></output></div>
        <div class="metrics" role="group"></div>
        <div class="wave-frame">
            <svg viewBox="0 0 520 190" role="img"><g></g><g class="probe"></g></svg>
            <div class="point" hidden><strong></strong><small></small></div>
        </div>
        <details><summary>Display limits</summary>
            <form class="thresholds">
                <label>Low<input type="number" step="any" placeholder="Off"></label>
                <label>High<input type="number" step="any" placeholder="Off"></label>
                <button>Apply</button><span role="status"></span>
            </form>
        </details>`;
    card.querySelector("h3").textContent = name;
    const readout = card.querySelector("output");
    const group = card.querySelector(".metrics");
    group.setAttribute("aria-label", name + " measurements");
    const svg = card.querySelector("svg");
    const [chart, probe] = svg.children;
    const tooltip = card.querySelector(".point");
    const [pointValue, pointTime] = tooltip.children;
    const [lowInput, highInput] = card.querySelectorAll("input");
    const form = card.querySelector("form");
    const status = form.querySelector("span");
    const rail = {chart, probe, tooltip, pointValue, pointTime, readout, cursor:null, view:null, unit:"V"};
    const metrics = [["Rail","rail","V"],["ADC pin","ADC pin","V"]];
    if (hasIna) metrics.push(["INA bus","INA bus","V"],["Current","current","mA"],["Power","power","mW"]);
    const buttons = metrics.map(([caption, metric, unit]) => {
        const button = document.createElement("button");
        button.type = "button";
        button.textContent = caption;
        button.addEventListener("click", () => {
            rail.signal = name + " " + metric + " (" + unit + ")";
            rail.unit = unit;
            svg.setAttribute("aria-label", name + " " + caption + " waveform in " + unit);
            for (const item of buttons) item.setAttribute("aria-pressed", String(item === button));
            const [low, high] = limits.get(rail.signal) ?? [null, null];
            lowInput.value = low ?? "";
            highInput.value = high ?? "";
            status.textContent = "";
            drawRail(rail);
        });
        group.append(button);
        return button;
    });
    form.addEventListener("submit", event => {
        event.preventDefault();
        const [low, high] = [lowInput, highInput].map(input => input.value === "" ? null : input.valueAsNumber);
        if (low !== null && high !== null && low >= high) {
            status.textContent = "Low must be below high.";
            return;
        }
        limits.set(rail.signal, [low, high]);
        alarms.delete(rail.signal);
        status.textContent = "Limits applied";
        drawRail(rail);
    });
    svg.addEventListener("pointermove", event => {
        const rect = svg.getBoundingClientRect();
        const x = (event.clientX - rect.left) / rect.width * 520;
        const y = (event.clientY - rect.top) / rect.height * 190;
        rail.cursor = x >= plot.left && x <= plot.right && y >= plot.top && y <= plot.bottom ? x : null;
        showPoint(rail);
    });
    svg.addEventListener("pointerleave", () => {
        rail.cursor = null;
        showPoint(rail);
    });
    rails.push(rail);
    el("rail-grid").append(card);
    buttons[0].click();
}

function showPoint(rail) {
    const {view, cursor, probe, tooltip} = rail;
    probe.replaceChildren();
    if (!view || cursor === null) {
        tooltip.hidden = true;
        return;
    }
    const {visible, x, y, start, seconds, end} = view;
    const target = start + (cursor - plot.left) / (plot.right - plot.left) * seconds;
    const [at, value] = visible.reduce((a, b) => Math.abs(a[0] - target) <= Math.abs(b[0] - target) ? a : b);
    const px = x(at);
    svgNode(probe, "line", {x1:px, y1:plot.top, x2:px, y2:plot.bottom, stroke:palette.text, "stroke-dasharray":"3 4"});
    svgNode(probe, "circle", {cx:px, cy:y(value), r:4, fill:palette.trace, stroke:"#101a29", "stroke-width":2});
    rail.pointValue.textContent = value.toFixed(3) + " " + rail.unit;
    rail.pointTime.textContent = new Date(at * 1000).toLocaleTimeString() + " (" +
        (at === end ? "0.0" : (at - end).toFixed(1)) + " s)";
    tooltip.style.left = (px / 520 * 100) + "%";
    tooltip.classList.toggle("point-right", px <= 260);
    tooltip.hidden = false;
}

function drawRail(rail) {
    const {signal, chart, readout} = rail;
    chart.replaceChildren();
    rail.view = null;
    const end = pausedAt ?? latest?.time;
    const seconds = Number(el("span").value);
    const start = end - seconds;
    const visible = ((frozen ?? data).get(signal) ?? []).filter(([time]) => time >= start && time <= end);
    const line = (x1,y1,x2,y2,stroke,extra={}) => svgNode(chart,"line",{x1,y1,x2,y2,stroke,...extra});
    const label = (x,y,value,extra={}) => svgNode(chart,"text",{x,y,fill:palette.text,"font-size":12,...extra},value);
    const sample = pausedAt === null ? latest : pausedSample;
    const value = sample?.signals[signal];
    const clipped = sample?.adc.find(([name, raw]) => raw === 255 && signal === name + " rail (V)");
    readout.textContent = Number.isFinite(value) ? value.toFixed(3) + " " + rail.unit :
        clipped ? "\u2265 " + clipped[3].toFixed(3) + " V" : "\u2014";
    if (!visible.length) {
        label(260,95,clipped ? "ADC saturated" : "Waiting for samples",{"text-anchor":"middle"});
        showPoint(rail);
        return;
    }
    const values = visible.map(([, value]) => value);
    const [low,high] = autoDomain(values,el("axis").value === "zero",resolutionFor(signal));
    const x = t => plot.left + (t-start) / seconds * (plot.right-plot.left);
    const y = v => plot.bottom - (v-low)/(high-low) * (plot.bottom-plot.top);
    for (let n=0; n<=4; n++) {
        const value = low + (high-low)*n/4;
        line(plot.left,y(value),plot.right,y(value),palette.grid);
        label(plot.left-7,y(value)+4,value.toFixed(3),{"text-anchor":"end"});
    }
    for (let n=0; n<=4; n++) {
        const t = start + n*seconds/4;
        line(x(t),plot.top,x(t),plot.bottom,palette.grid);
        label(x(t),plot.bottom+18,n === 4 ? "0 s" : ((t-end).toFixed(1).replace(/\.0$/, "") + " s"),
              {"text-anchor":n === 4 ? "end" : n === 0 ? "start" : "middle"});
    }
    for (const value of limits.get(signal) ?? []) {
        if (value !== null && value >= low && value <= high) {
            line(plot.left,y(value),plot.right,y(value),palette.limit,{"stroke-dasharray":"6 5"});
        }
    }
    if (visible.length > 1) {
        let path = "M " + x(visible[0][0]) + " " + y(visible[0][1]);
        for (const [at,value] of visible.slice(1)) path += " H " + x(at) + " V " + y(value);
        svgNode(chart,"path",{d:path,fill:"none",stroke:palette.trace,"stroke-width":2});
    }
    const [at,lastValue] = visible.at(-1);
    svgNode(chart,"circle",{cx:x(at),cy:y(lastValue),r:3,fill:palette.trace});
    rail.view = {visible,x,y,start,seconds,end};
    showPoint(rail);
}

function draw() {
    for (const rail of rails) drawRail(rail);
}
function formatRow(table, entries) {
    const rows = entries.map(values => {
        const row = document.createElement("tr");
        for (const value of values) {
            const cell = document.createElement("td");
            cell.textContent = value;
            row.append(cell);
        }
        return row;
    });
    el(table).replaceChildren(...rows);
}
function log(message) {
    const row = document.createElement("li");
    row.textContent = new Date().toLocaleTimeString()+"  "+message;
    el("events").prepend(row);
    if (el("events").children.length>50) el("events").lastElementChild.remove();
}
function display(sample) {
    if (sample.error) {
        el("status").textContent = sample.error;
        el("status").classList.add("warn");
        return;
    }
    const old = latest;
    latest = sample;
    if (old && (sample.sweep < old.sweep || sample.sample < old.sample)) {
        data.clear(); alarms.clear(); pausedAt = null; frozen = null; pausedSample = null; last = null;
        el("pause").textContent = "Pause plot";
        el("pause").setAttribute("aria-pressed","false");
        log("Firmware restarted");
    }
    el("status").classList.remove("warn");
    el("status").textContent = "Live telemetry · sweep " + sample.sweep + " · INA sample " + sample.sample;
    el("boot").textContent = "RAM application · CFSR 0x"+sample.faults[0].toString(16)+
        " · HFSR 0x"+sample.faults[1].toString(16);
    const [state,flags,asserted,released] = sample.alert;
    const alert = ["Waiting","Armed","Passed","Failed","Precondition not met"][state] ?? "Unknown";
    el("alert").textContent = alert + " · FLAGS 0x"+flags.toString(16)+
        (asserted && released ? " · PP10 asserted and released" : "");
    el("reference").textContent = "VREF+ "+sample.reference.toFixed(3)+" V · VREFINT "+sample.vrefint.toFixed(3)+" V";
    const alertState = state+":"+flags;
    if (state >= 2 && alertState !== alertKey) log("INA self-test "+alert.toLowerCase()+" · FLAGS 0x"+flags.toString(16));
    alertKey = alertState;
    const key = [sample.sweep,sample.sample].join(":");
    if (key === last) return;
    last = key;
    if (!rails.length) {
        const inaRails = new Set(sample.ina.map(([name]) => name));
        for (const [name] of sample.adc) addRail(name, inaRails.has(name));
    }
    for (const [name,value] of Object.entries(sample.signals)) {
        if (!data.has(name)) data.set(name,[]);
        const samples = data.get(name);
        samples.push([sample.time,value]);
        while (samples.length>500 || samples[0][0]<sample.time-130) samples.shift();
        const [low,high] = limits.get(name) ?? [null,null];
        const outside = (low !== null && value < low) || (high !== null && value > high);
        if (outside && !alarms.get(name)) log(name+" crossed display limit · "+value.toFixed(3));
        if (!outside && alarms.get(name)) log(name+" back within display limits");
        alarms.set(name,outside);
    }
    formatRow("adc",sample.adc.map(([rail,raw,pin,estimate]) =>
        [rail,raw,pin.toFixed(3),(raw===255 ? "≥" : "")+estimate.toFixed(3)]));
    formatRow("ina",sample.ina.map(([rail,bus,,shunt,current,power]) =>
        [rail,bus.toFixed(3),shunt.toFixed(4),current.toFixed(2),power.toFixed(2)]));
    draw();
}
async function poll() {
    try {
        const response = await fetch("/api/telemetry",{cache:"no-store"});
        if (!response.ok) throw new Error("HTTP "+response.status);
        display(await response.json());
    } catch (error) {
        el("status").textContent = "Dashboard connection interrupted · "+error.message;
        el("status").classList.add("warn");
    } finally {
        window.setTimeout(poll,500);
    }
}
function init() {
    for (const id of ["span","axis"]) el(id).addEventListener("change",draw);
    el("pause").addEventListener("click",() => {
        if (!latest) return;
        pausedAt = pausedAt === null ? latest.time : null;
        pausedSample = pausedAt === null ? null : latest;
        frozen = pausedAt === null ? null : new Map([...data].map(([name, points]) => [name, points.slice()]));
        el("pause").textContent = pausedAt === null ? "Pause plot" : "Resume plot";
        el("pause").setAttribute("aria-pressed",String(pausedAt !== null));
        draw();
    });
    draw();
    poll();
}
if (typeof document !== "undefined") init();
