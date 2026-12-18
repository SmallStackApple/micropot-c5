import { AlertTriangle, CheckCircle2, Info, OctagonAlert } from "lucide-react";
import type { AlertLevel } from "../types";

const icons = {
  ok: CheckCircle2,
  info: Info,
  warn: AlertTriangle,
  danger: OctagonAlert,
};

export function StatusIcon({ level, size = 17 }: { level: AlertLevel; size?: number }) {
  const Icon = icons[level];
  return <Icon size={size} aria-hidden="true" />;
}

export function StatusBadge({ online }: { online: boolean }) {
  return <span className={`status-badge ${online ? "is-online" : "is-offline"}`}>
    <span className="status-dot" aria-hidden="true" />{online ? "在线" : "离线"}
  </span>;
}

export function Tag({ children, tone = "default" }: { children: React.ReactNode; tone?: "default" | "warn" | "danger" | "accent" }) {
  return <span className={`tag tag--${tone}`}>{children}</span>;
}
