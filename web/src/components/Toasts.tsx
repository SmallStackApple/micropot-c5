import { useEffect, useRef } from "react";
import { CheckCircle2, Info, TriangleAlert, X } from "lucide-react";
import type { AlertLevel } from "../types";

export interface ToastItem {
  id: number;
  level: AlertLevel;
  title: string;
  message?: string;
}

export function ToastRegion({ items, dismiss }: { items: ToastItem[]; dismiss: (id: number) => void }) {
  return <div className="toast-region" aria-live="polite" aria-atomic="false">
    {items.map((item) => <Toast key={item.id} item={item} dismiss={dismiss} />)}
  </div>;
}

function Toast({ item, dismiss }: { item: ToastItem; dismiss: (id: number) => void }) {
  const timer = useRef<ReturnType<typeof setTimeout> | null>(null);
  useEffect(() => {
    if (item.level !== "danger") timer.current = setTimeout(() => dismiss(item.id), 6000);
    return () => { if (timer.current) clearTimeout(timer.current); };
  }, [item.id, item.level, dismiss]);
  const Icon = item.level === "ok" ? CheckCircle2 : item.level === "info" ? Info : TriangleAlert;
  return <div className={`toast toast--${item.level}`} role={item.level === "danger" ? "alert" : "status"}>
    <Icon size={19} aria-hidden="true" />
    <div><strong>{item.title}</strong>{item.message && <p>{item.message}</p>}</div>
    <button className="icon-button" type="button" aria-label="关闭通知" onClick={() => dismiss(item.id)}><X size={16} /></button>
  </div>;
}
