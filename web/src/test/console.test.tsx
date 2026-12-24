import { QueryClient, QueryClientProvider } from "@tanstack/react-query";
import { MemoryRouter } from "react-router-dom";
import { fireEvent, render, screen, waitFor, within } from "@testing-library/react";
import userEvent from "@testing-library/user-event";
import { beforeEach, describe, expect, it, vi } from "vitest";
import { App } from "../App";
import { setToken } from "../lib/api";
import { eventTypeLabel } from "../lib/format";

const device = { name: "lab-node", host: "192.0.2.10", port: 55555, proto: "udp", online: true, logs: "logs", status: { version: "0.5.0", heap_free: 131072, uptime_s: 120, sessions_active: 2 }, last_seen: 100 };
const state = { ok: true, now: 100, poll_interval: 2, devices: [device], collector: { enabled: true, routed: 42, unmatched: 0, log_root: "logs" }, alerts: [] };
let requests: Array<{ url: string; body: Record<string, unknown> | null }>;
let failKey = "";
let authenticated = true;
beforeEach(() => {
  requests = []; failKey = ""; authenticated = true; setToken("");
  vi.stubGlobal("fetch", vi.fn(async (input: string, init?: RequestInit) => {
    const url = String(input); const body = init?.body ? JSON.parse(String(init.body)) : null;
    requests.push({ url, body });
    if (!authenticated && new Headers(init?.headers).get("X-Token") !== "valid") return new Response(JSON.stringify({ ok: false, err: "unauthorized" }), { status: 401 });
    if (url === "/api/state") return Response.json(state);
    if (url.endsWith("/cfg")) return Response.json({ ok: true, cfg: { "log.host": "192.0.2.1", "log.port": "9999", "perf.int_ms": "30000" } });
    if (url.endsWith("/perf")) return Response.json({ ok: true, perf: null, history: [], file: null });
    if (url.endsWith("/cmd") && body?.key === failKey) return new Response(JSON.stringify({ ok: false, err: "device rejected value" }), { status: 400 });
    if (url.includes("/logs")) return Response.json({ ok: true, files: ["micropot-20261218.jsonl"], file: "micropot-20261218.jsonl", events: [{ boot: 1, ts: 12000, seq: 1, proto: "ssh", evt: "auth_attempt", sip: "192.0.2.55", data: { user: "root" } }], offset: 100, size: 100, eof: true });
    return Response.json({ ok: true });
  }));
});

function mount(path = "/") {
  const client = new QueryClient({ defaultOptions: { queries: { retry: false, gcTime: 0 } } });
  render(<QueryClientProvider client={client}><MemoryRouter initialEntries={[path]}><App /></MemoryRouter></QueryClientProvider>);
  return client;
}

describe("operations console workflows", () => {
  it("formats historical and short event names without duplicate prefixes", () => {
    expect(eventTypeLabel({ proto: "telnet", evt: "telnet.connect" })).toBe("telnet.connect");
    expect(eventTypeLabel({ proto: "system", evt: "perf" })).toBe("system.perf");
  });
  it("keeps device registration input across background state refresh", async () => {
    const client = mount();
    await screen.findByRole("heading", { name: "设备总览" });
    await userEvent.click(screen.getAllByRole("button", { name: "添加设备" })[0]);
    const name = screen.getByLabelText(/^设备名称/);
    await userEvent.type(name, "new-node");
    client.setQueryData(["state"], { ...state, now: 101 });
    expect(name).toHaveValue("new-node");
    await userEvent.type(screen.getByLabelText("管理地址"), "192.0.2.20");
    await userEvent.type(screen.getByLabelText("PSK 预共享密钥"), "secret");
    await userEvent.click(within(screen.getByRole("dialog")).getByRole("button", { name: "添加设备" }));
    await waitFor(() => expect(requests.some(r => r.url === "/api/devices" && r.body?.name === "new-node")).toBe(true));
    const added = requests.find(r => r.url === "/api/devices" && r.body?.name === "new-node");
    expect(added?.body?.proto).toBe("stream");
    expect(added?.body?.event_host).toBe("");
  });

  it("filters the overview device table and exposes device context", async () => {
    const client = mount();
    await screen.findByRole("heading", { name: "设备总览" });
    expect(screen.getByText("0.5.0")).toBeInTheDocument();
    const stateWithOffline = { ...state, devices: [device, { ...device, name: "lab-offline", online: false, host: "192.0.2.11" }] };
    client.setQueryData(["state"], stateWithOffline);
    await userEvent.click(await screen.findByRole("button", { name: "离线" }));
    const table = screen.getByRole("table");
    expect(within(table).getByRole("link", { name: "查看设备 lab-offline" })).toBeInTheDocument();
    expect(within(table).queryByRole("link", { name: "查看设备 lab-node" })).not.toBeInTheDocument();
  });

  it("changes the device and page refresh interval", async () => {
    mount();
    const interval = await screen.findByLabelText("状态刷新间隔");
    expect(interval).toHaveValue("2");
    await userEvent.selectOptions(interval, "1");
    await waitFor(() => expect(requests.some(r => r.url === "/api/settings/poll" && r.body?.poll_interval === 1)).toBe(true));
  });

  it("changes the device performance report interval from the running centre", async () => {
    mount("/devices/lab-node");
    const interval = await screen.findByLabelText("性能回报间隔");
    await waitFor(() => expect(interval).toHaveValue("30000"));
    await userEvent.selectOptions(interval, "500");
    await waitFor(() => expect(requests.some(r => r.url === "/api/dev/lab-node/cmd" && r.body?.cmd === "set" && r.body?.key === "perf.int_ms" && r.body?.value === "500")).toBe(true));
  });

  it("retains unsaved configuration when a later device write fails", async () => {
    failKey = "log.port";
    mount("/devices/lab-node/settings");
    const host = await screen.findByLabelText(/日志目标地址.*log\.host/);
    fireEvent.change(host, { target: { value: "192.0.2.9" } });
    fireEvent.change(screen.getByLabelText(/日志端口.*log\.port/), { target: { value: "10000" } });
    await userEvent.click(screen.getByRole("button", { name: "保存配置" }));
    expect(await screen.findByText(/已保存 1 项；device rejected value/)).toBeInTheDocument();
    expect(screen.getByLabelText(/日志端口.*log\.port/)).toHaveValue("10000");
    expect(screen.getByText("1 项待保存")).toBeInTheDocument();
    expect(screen.getByText(/网络、槽位及服务等参数将在设备重启后生效/)).toBeInTheDocument();
  });

  it("requires matching device name before registry removal", async () => {
    mount("/devices/lab-node/settings");
    await userEvent.click(await screen.findByRole("button", { name: "移除注册设备" }));
    const remove = screen.getByRole("button", { name: "移除设备" });
    expect(remove).toBeDisabled();
    await userEvent.type(screen.getByLabelText(/输入设备名/), "wrong");
    expect(remove).toBeDisabled();
    fireEvent.change(screen.getByLabelText(/输入设备名/), { target: { value: "lab-node" } });
    await userEvent.click(remove);
    await waitFor(() => expect(requests.some(r => r.url.endsWith("/delete"))).toBe(true));
  });

  it("authenticates with X-Token and reloads protected state", async () => {
    authenticated = false; mount();
    await userEvent.type(await screen.findByLabelText("访问口令"), "valid");
    await userEvent.click(screen.getByRole("button", { name: "解锁控制台" }));
    expect(await screen.findByRole("heading", { name: "设备总览" })).toBeInTheDocument();
    expect(screen.queryByRole("dialog")).not.toBeInTheDocument();
  });

  it("filters logs and exposes the complete event payload", async () => {
    mount("/devices/lab-node/logs");
    await userEvent.click(await screen.findByRole("button", { name: "查看详情" }));
    expect(screen.getByRole("heading", { name: "事件详情" })).toBeInTheDocument();
    expect(screen.getByText(/"user": "root"/)).toBeInTheDocument();
    await userEvent.click(screen.getByRole("button", { name: "关闭事件详情" }));
    await userEvent.type(screen.getByLabelText("搜索事件、IP 或内容"), "not-present");
    expect(screen.getByRole("heading", { name: "没有匹配的事件" })).toBeInTheDocument();
  });
});
