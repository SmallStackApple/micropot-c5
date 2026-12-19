import type {
  CommandInput,
  DeviceInput,
  Device,
  LogsResponse,
  PerfResponse,
  SlotsResponse,
  StateResponse,
  TaskInfo,
} from "../types";

const TOKEN_KEY = "mpw_token";
let token = sessionStorage.getItem(TOKEN_KEY) || "";

export class ApiError extends Error {
  status: number;
  constructor(message: string, status = 0) {
    super(message);
    this.name = "ApiError";
    this.status = status;
  }
}

export function setToken(value: string) {
  token = value;
  if (value) sessionStorage.setItem(TOKEN_KEY, value);
  else sessionStorage.removeItem(TOKEN_KEY);
}

export function hasToken() {
  return Boolean(token);
}

async function request<T>(path: string, init: RequestInit = {}): Promise<T> {
  const headers = new Headers(init.headers);
  if (token) headers.set("X-Token", token);
  if (init.body) headers.set("Content-Type", "application/json");
  const response = await fetch(path, { ...init, headers });
  if (response.status === 401) {
    window.dispatchEvent(new Event("mp:auth-required"));
    throw new ApiError("需要访问口令", 401);
  }
  const payload = await response.json().catch(() => null) as { ok?: boolean; err?: string; detail?: string } | null;
  if (!response.ok || !payload || payload.ok === false) {
    throw new ApiError(payload?.err || payload?.detail || `请求失败（${response.status}）`, response.status);
  }
  return payload as T;
}

function devicePath(name: string, operation: string) {
  return `/api/dev/${encodeURIComponent(name)}/${operation}`;
}

export const api = {
  state: () => request<StateResponse>("/api/state"),
  setPollInterval: (poll_interval: number) => request<{ ok: true; poll_interval: number }>("/api/settings/poll", {
    method: "POST", body: JSON.stringify({ poll_interval }),
  }),
  login: async (value: string) => {
    setToken(value);
    try { return await api.state(); }
    catch (error) { setToken(""); throw error; }
  },
  addDevice: (input: DeviceInput) => request<{ ok: true }>("/api/devices", {
    method: "POST", body: JSON.stringify(input),
  }),
  deleteDevice: (name: string) => request<{ ok: true }>(devicePath(name, "delete"), {
    method: "POST", body: "{}",
  }),
  command: (name: string, input: CommandInput) => request<{ ok: true; result?: unknown }>(devicePath(name, "cmd"), {
    method: "POST", body: JSON.stringify(input),
  }),
  status: (name: string) => request<{ ok: true; status: import("../types").DeviceStatus; logstats: Device["logstats"] }>(devicePath(name, "status")),
  perf: (name: string) => request<PerfResponse>(devicePath(name, "perf")),
  slots: (name: string) => request<SlotsResponse>(devicePath(name, "slots")),
  cfg: (name: string) => request<{ ok: true; cfg: Record<string, string> }>(devicePath(name, "cfg")),
  tasks: (name: string) => request<{ ok: true; items?: TaskInfo[]; tasks?: TaskInfo[] }>(devicePath(name, "tasks")),
  logs: (name: string, options: { file?: string; after?: number | null; before?: number | null; limit?: number } = {}) => {
    const query = new URLSearchParams();
    if (options.file) query.set("file", options.file);
    if (options.after != null) query.set("after", String(options.after));
    if (options.before != null) query.set("before", String(options.before));
    if (options.limit) query.set("limit", String(options.limit));
    const suffix = query.size ? `?${query}` : "";
    return request<LogsResponse>(devicePath(name, "logs") + suffix);
  },
  export: async (name: string, file: string, format: "jsonl" | "csv") => {
    const headers = new Headers();
    if (token) headers.set("X-Token", token);
    const query = new URLSearchParams({ file, fmt: format });
    const response = await fetch(`${devicePath(name, "export")}?${query}`, { headers });
    if (response.status === 401) {
      window.dispatchEvent(new Event("mp:auth-required"));
      throw new ApiError("需要访问口令", 401);
    }
    if (!response.ok) {
      const payload = await response.json().catch(() => null) as { err?: string } | null;
      throw new ApiError(payload?.err || "导出失败", response.status);
    }
    const blob = await response.blob();
    const disposition = response.headers.get("Content-Disposition") || "";
    const match = /filename="?([^";]+)"?/.exec(disposition);
    const filename = match?.[1] || `${name}-${file}.${format}`;
    const url = URL.createObjectURL(blob);
    const anchor = document.createElement("a");
    anchor.href = url;
    anchor.download = filename;
    document.body.append(anchor);
    anchor.click();
    anchor.remove();
    setTimeout(() => URL.revokeObjectURL(url), 1000);
  },
};
