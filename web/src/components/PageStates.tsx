import { AlertTriangle, Inbox, LoaderCircle } from "lucide-react";

export function LoadingState({ label = "正在读取设备数据…" }: { label?: string }) {
  return <div className="page-state" role="status"><LoaderCircle className="spin" size={24} aria-hidden="true" /><p>{label}</p></div>;
}

export function EmptyState({ title, description, action }: { title: string; description: string; action?: React.ReactNode }) {
  return <div className="page-state page-state--empty"><Inbox size={30} aria-hidden="true" /><h2>{title}</h2><p>{description}</p>{action}</div>;
}

export function ErrorState({ title = "无法读取数据", message, retry }: { title?: string; message: string; retry?: () => void }) {
  return <div className="page-state page-state--error" role="alert"><AlertTriangle size={26} aria-hidden="true" /><h2>{title}</h2><p>{message}</p>{retry && <button className="btn btn--secondary" type="button" onClick={retry}>重试请求</button>}</div>;
}

export function InlineNotice({ children, tone = "warn" }: { children: React.ReactNode; tone?: "warn" | "danger" | "info" }) {
  return <div className={`inline-notice inline-notice--${tone}`} role={tone === "danger" ? "alert" : "status"}><AlertTriangle size={18} aria-hidden="true" /><div>{children}</div></div>;
}
