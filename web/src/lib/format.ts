import type { MicroPotEvent } from "../types";

export function formatBytes(value: unknown, decimals = 1): string {
  if (value == null || !Number.isFinite(Number(value))) return "—";
  const bytes = Number(value);
  if (Math.abs(bytes) >= 1024 ** 3) return `${(bytes / 1024 ** 3).toFixed(decimals)} GB`;
  if (Math.abs(bytes) >= 1024 ** 2) return `${(bytes / 1024 ** 2).toFixed(decimals)} MB`;
  if (Math.abs(bytes) >= 1024) return `${(bytes / 1024).toFixed(decimals)} KB`;
  return `${Math.round(bytes)} B`;
}

export function formatNumber(value: unknown, decimals = 0): string {
  if (value == null || !Number.isFinite(Number(value))) return "—";
  return Number(value).toLocaleString("zh-CN", {
    minimumFractionDigits: decimals,
    maximumFractionDigits: decimals,
  });
}

export function formatUptime(value: unknown): string {
  if (value == null || !Number.isFinite(Number(value))) return "—";
  const total = Math.max(0, Math.floor(Number(value)));
  const days = Math.floor(total / 86400);
  const pad = (n: number) => String(n).padStart(2, "0");
  const time = `${pad(Math.floor(total % 86400 / 3600))}:${pad(Math.floor(total % 3600 / 60))}:${pad(total % 60)}`;
  return days ? `${days} 天 ${time}` : time;
}

export function formatClock(value: number | null | undefined): string {
  if (!value) return "从未";
  return new Date(value * 1000).toLocaleString("zh-CN", { hour12: false });
}

export function formatEventTime(event: MicroPotEvent): string {
  const ts = event.ts;
  if (ts == null) return "—";
  if (ts >= 1e11) return new Date(ts).toLocaleString("zh-CN", { hour12: false });
  const seconds = Math.floor(ts / 1000);
  const days = Math.floor(seconds / 86400);
  const pad = (n: number) => String(n).padStart(2, "0");
  const time = `${pad(Math.floor(seconds % 86400 / 3600))}:${pad(Math.floor(seconds % 3600 / 60))}:${pad(seconds % 60)}`;
  return `T+${days ? `${days}d ` : ""}${time}${event.boot != null ? ` · b${event.boot}` : ""}`;
}

export function eventSummary(event: MicroPotEvent): string {
  return Object.entries(event.data || {})
    .map(([key, value]) => `${key}=${typeof value === "object" ? JSON.stringify(value) : String(value)}`)
    .join("  ") || "无附加字段";
}

export function eventTypeLabel(event: Pick<MicroPotEvent, "evt" | "proto">): string {
  const type = event.evt || "event";
  return event.proto && !type.startsWith(`${event.proto}.`) && !type.includes(".") ? `${event.proto}.${type}` : type;
}

export function eventTone(event: MicroPotEvent): "danger" | "warn" | "info" | "default" {
  const name = event.evt || "";
  if (/dropped|overload|fail|alert/i.test(name)) return "danger";
  if (/login|auth/i.test(name)) return "warn";
  if (/connect|request|command/i.test(name)) return "info";
  return "default";
}

export function statusNumber(status: Record<string, unknown> | null, perf: Record<string, number> | undefined, key: string): number | undefined {
  const current = status?.[key];
  if (typeof current === "number") return current;
  const historic = perf?.[key];
  return typeof historic === "number" ? historic : undefined;
}
