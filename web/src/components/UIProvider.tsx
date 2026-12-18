import { createContext, useCallback, useContext, useEffect, useMemo, useRef, useState } from "react";
import { useMutation, useQueryClient } from "@tanstack/react-query";
import { Plus, RadioTower } from "lucide-react";
import { api } from "../lib/api";
import { formatClock } from "../lib/format";
import { useStateQuery } from "../hooks/useDevices";
import type { AlertLevel, DeviceInput } from "../types";
import { Modal } from "../components/Modal";
import { EmptyState } from "../components/PageStates";
import { StatusIcon } from "../components/Status";
import { ToastRegion, type ToastItem } from "../components/Toasts";

interface UIContextValue {
  openAddDevice: () => void;
  openAlerts: () => void;
  toast: (level: AlertLevel, title: string, message?: string) => void;
}

const UIContext = createContext<UIContextValue | null>(null);

export function useUI() {
  const value = useContext(UIContext);
  if (!value) throw new Error("useUI must be used inside UIProvider");
  return value;
}

export function UIProvider({ children }: { children: React.ReactNode }) {
  const [adding, setAdding] = useState(false);
  const [alertsOpen, setAlertsOpen] = useState(false);
  const [toasts, setToasts] = useState<ToastItem[]>([]);
  const nextToast = useRef(0);
  const seenAlert = useRef<number | null>(null);
  const state = useStateQuery();
  const dismiss = useCallback((id: number) => setToasts((items) => items.filter((item) => item.id !== id)), []);
  const toast = useCallback((level: AlertLevel, title: string, message?: string) => {
    const id = ++nextToast.current;
    setToasts((items) => [...items.slice(-4), { id, level, title, message }]);
  }, []);

  useEffect(() => {
    const alerts = state.data?.alerts;
    if (!alerts) return;
    const newest = alerts.reduce((max, item) => Math.max(max, item.id), 0);
    if (seenAlert.current == null) {
      seenAlert.current = newest;
      return;
    }
    for (const alert of alerts) {
      if (alert.id > seenAlert.current) toast(alert.level, alert.device, alert.msg);
    }
    seenAlert.current = newest;
  }, [state.data?.alerts, toast]);

  const value = useMemo(() => ({
    openAddDevice: () => setAdding(true),
    openAlerts: () => setAlertsOpen(true),
    toast,
  }), [toast]);

  return <UIContext.Provider value={value}>
    {children}
    {adding && <AddDeviceDialog onClose={() => setAdding(false)} />}
    {alertsOpen && <Modal title="最近告警" variant="drawer" onClose={() => setAlertsOpen(false)}>
      {state.data?.alerts.length ? <ol className="alert-list">
        {[...state.data.alerts].reverse().map((alert) => <li key={alert.id} className={`alert-list__item alert-list__item--${alert.level}`}>
          <StatusIcon level={alert.level} />
          <div><div className="alert-list__meta"><strong>{alert.device}</strong><time>{formatClock(alert.ts)}</time></div><p>{alert.msg}</p></div>
        </li>)}
      </ol> : <EmptyState title="没有运行告警" description="设备上下线和日志丢弃变化会记录在这里。" />}
    </Modal>}
    <ToastRegion items={toasts} dismiss={dismiss} />
  </UIContext.Provider>;
}

function AddDeviceDialog({ onClose }: { onClose: () => void }) {
  const queryClient = useQueryClient();
  const { toast } = useUI();
  const collector = useStateQuery().data?.collector;
  const [error, setError] = useState("");
  const mutation = useMutation({
    mutationFn: (input: DeviceInput) => api.addDevice(input),
    onSuccess: async (_result, input) => {
      await queryClient.invalidateQueries({ queryKey: ["state"] });
      toast("ok", "设备已添加", input.name);
      onClose();
    },
    onError: (cause) => setError(cause.message),
  });
  const submit = (event: React.FormEvent<HTMLFormElement>) => {
    event.preventDefault();
    setError("");
    const data = new FormData(event.currentTarget);
    mutation.mutate({
      name: String(data.get("name") || "").trim(),
      host: String(data.get("host") || "").trim(),
      event_host: String(data.get("event_host") || "").trim(),
      port: Number(data.get("port") || 55555),
      proto: data.get("proto") === "tcp" ? "tcp" : "udp",
      psk: String(data.get("psk") || ""),
      logs: String(data.get("logs") || "").trim() || collector?.log_root || "logs",
    });
  };
  return <Modal title="添加设备" onClose={onClose} footer={
    <>
      <button className="btn btn--secondary" type="button" onClick={onClose}>取消添加</button>
      <button className="btn btn--primary" type="submit" form="add-device-form" disabled={mutation.isPending}>
        <Plus size={17} aria-hidden="true" />{mutation.isPending ? "正在添加…" : "添加设备"}
      </button>
    </>
  }>
    <form id="add-device-form" className="form-grid" onSubmit={submit}>
      <p className="form-intro">注册管理端点。预共享密钥必须与设备的 <code>ctl.psk</code> 一致。</p>
      <label className="field"><span>设备名称</span><input name="name" required autoFocus pattern="[A-Za-z0-9_.-]{1,32}" placeholder="hik-cam" autoComplete="off" /><small>1–32 位字母、数字、点、下划线或连字符</small></label>
      <div className="form-row">
        <label className="field"><span>管理地址</span><input name="host" required placeholder="192.168.1.15" inputMode="decimal" /></label>
        <label className="field field--port"><span>控制端口</span><input name="port" type="number" required min={1} max={65535} defaultValue={55555} /></label>
      </div>
      <label className="field"><span>日志源 IP</span><input name="event_host" placeholder="192.168.1.100" inputMode="decimal" /><small>多设备采集时填写主设备地址，用于隔离日志</small></label>
      <label className="field"><span>管理协议</span><select name="proto" defaultValue="udp"><option value="udp">UDP</option><option value="tcp">TCP</option></select></label>
      <label className="field"><span>PSK 预共享密钥</span><input name="psk" type="password" required autoComplete="new-password" /></label>
      <label className="field"><span>日志目录</span><input name="logs" defaultValue={collector?.log_root || "logs"} /></label>
      {error && <p className="form-error" role="alert">{error}</p>}
    </form>
  </Modal>;
}

export function CollectorBadge() {
  const { data } = useStateQuery();
  const collector = data?.collector;
  if (!collector) return null;
  return <span className={`collector-badge ${collector.error ? "has-error" : ""}`}>
    <RadioTower size={15} aria-hidden="true" />
    {collector.error ? "采集器异常" : collector.enabled ? `${collector.proto?.toUpperCase() || ""} 采集中`.trim() : "外部采集器"}
  </span>;
}
