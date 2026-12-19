import { lazy, Suspense, useEffect, useRef, useState } from "react";
import { NavLink, Navigate, Outlet, Route, Routes, useParams } from "react-router-dom";
import { Activity, ArrowLeft, ArrowUpRight, Bell, Boxes, ChevronRight, LayoutGrid, LockKeyhole, Menu, Plus, RadioTower, ScrollText, Settings2, X } from "lucide-react";
import { useQueryClient } from "@tanstack/react-query";
import { UIProvider, useUI, CollectorBadge } from "./components/UIProvider";
import { Modal } from "./components/Modal";
import { ErrorState, LoadingState } from "./components/PageStates";
import { StatusBadge } from "./components/Status";
import { useDevice, useStateQuery } from "./hooks/useDevices";
import { api, setToken } from "./lib/api";
import { Overview, Running } from "./pages/Overview";
const Logs = lazy(() => import("./pages/Logs").then(module => ({ default: module.Logs })));
const Configuration = lazy(() => import("./pages/Configuration").then(module => ({ default: module.Configuration })));

export function App() {
  const [locked, setLocked] = useState(false);
  useEffect(() => {
    const handler = () => setLocked(true);
    window.addEventListener("mp:auth-required", handler);
    return () => window.removeEventListener("mp:auth-required", handler);
  }, []);
  return <UIProvider><Routes><Route element={<Shell onLock={() => { setToken(""); setLocked(true); }} />}>
    <Route index element={<Overview />} />
    <Route path="devices/:name" element={<DeviceLayout />}>
      <Route index element={<Running />} />
      <Route path="logs" element={<Logs />} />
      <Route path="slots" element={<Configuration mode="slots" />} />
      <Route path="settings" element={<Configuration mode="settings" />} />
    </Route>
    <Route path="*" element={<Navigate to="/" replace />} />
  </Route></Routes>{locked && <Login onSuccess={() => setLocked(false)} />}</UIProvider>;
}

function Shell({ onLock }: { onLock: () => void }) {
  const [menu, setMenu] = useState(false);
  const sidebar = useRef<HTMLElement>(null);
  const workspace = useRef<HTMLDivElement>(null);
  useEffect(() => {
    if (!menu) return;
    const previous = document.activeElement as HTMLElement | null;
    const overflow = document.body.style.overflow;
    document.body.style.overflow = "hidden";
    workspace.current?.setAttribute("inert", "");
    const controls = () => [...(sidebar.current?.querySelectorAll<HTMLElement>('a[href], button:not(:disabled)') ?? [])].filter(element => element.getClientRects().length > 0);
    controls()[0]?.focus();
    const keydown = (event: KeyboardEvent) => {
      if (event.key === "Escape") { event.preventDefault(); setMenu(false); }
      if (event.key !== "Tab") return;
      const items = controls();
      const first = items[0], last = items.at(-1);
      if (event.shiftKey && document.activeElement === first) { event.preventDefault(); last?.focus(); }
      else if (!event.shiftKey && document.activeElement === last) { event.preventDefault(); first?.focus(); }
    };
    const resize = () => { if (window.innerWidth >= 640) setMenu(false); };
    document.addEventListener("keydown", keydown);
    window.addEventListener("resize", resize);
    return () => {
      document.body.style.overflow = overflow;
      workspace.current?.removeAttribute("inert");
      document.removeEventListener("keydown", keydown);
      window.removeEventListener("resize", resize);
      previous?.focus();
    };
  }, [menu]);
  const { openAddDevice, openAlerts, toast } = useUI();
  const state = useStateQuery();
  const client = useQueryClient();
  const changePollInterval = async (value: number) => {
    try {
      await api.setPollInterval(value);
      await client.invalidateQueries({ queryKey: ["state"] });
    } catch (error) {
      toast("danger", "刷新设置失败", (error as Error).message);
    }
  };
  return <div className="console app-frame">
    <a className="skip-link" href="#workspace">跳到主要内容</a>
    <aside ref={sidebar} className={`sidebar ${menu ? "is-open" : ""}`} aria-label="设备导航" role={menu ? "dialog" : undefined} aria-modal={menu || undefined}>
      <NavLink to="/" className="brand" onClick={() => setMenu(false)}><span className="brand-mark" aria-hidden="true"><i /><i /><i /></span><span>MicroPot<span className="brand-sub">OPERATIONS / C5</span></span></NavLink>
      <button className="icon-button mobile-close" aria-label="关闭导航" onClick={() => setMenu(false)}><X size={20} /></button>
      <NavLink to="/" end className="nav-item" onClick={() => setMenu(false)}><LayoutGrid size={18} />设备总览<ChevronRight size={14} /></NavLink>
      <div className="nav-label">设备工作区 <span>{state.data?.devices.length ?? "—"}</span></div>
      <nav className="device-nav">{state.data?.devices.map(device => <NavLink key={device.name} to={`/devices/${encodeURIComponent(device.name)}`} className="device-nav__item" onClick={() => setMenu(false)}>
        <span className={`status-dot ${device.online ? "online" : "offline"}`} /><span><strong>{device.name}</strong><small>{device.host}</small></span><ChevronRight size={14} />
      </NavLink>)}</nav>
      <button className="sidebar-add" onClick={() => { openAddDevice(); setMenu(false); }}><Plus size={17} />添加设备</button>
      <div className="sidebar-bottom"><CollectorBadge /><button className="text-button" onClick={onLock}><LockKeyhole size={14} />切换访问口令</button></div>
    </aside>
    <div ref={workspace} className="workspace">
      <header className="topbar">
        <div className="topbar__left"><button className="icon-button mobile-menu" aria-label="打开导航" aria-expanded={menu} onClick={() => setMenu(true)}><Menu size={21} /></button><span className="breadcrumb">控制台 <span>/</span> 设备运维</span></div>
        <div className="topbar__right">
          <label className="refresh-control"><span className="sr-only">状态刷新间隔</span><select aria-label="状态刷新间隔" value={state.data?.poll_interval ?? 2} onChange={event => void changePollInterval(Number(event.target.value))}>{[1, 2, 5, 10].map(seconds => <option key={seconds} value={seconds}>{seconds} 秒</option>)}</select></label>
          <span className={`live-label ${state.isError ? "live-label--error" : state.isPending ? "live-label--pending" : ""}`}><span className="status-dot" />{state.isError ? "连接中断" : state.isPending ? "正在连接" : `每 ${state.data?.poll_interval ?? 2} 秒更新`}</span>
          <button className="icon-button" aria-label="查看最近告警" onClick={openAlerts}><Bell size={18} /><span className="notification-count">{state.data?.alerts.length ?? "—"}</span></button>
        </div>
      </header>
      <main id="workspace" className="page-content" tabIndex={-1}><Suspense fallback={<LoadingState />}><Outlet /></Suspense></main>
      <footer className="console-footer"><span>MicroPot-C5 / 设备运维控制台</span><span><RadioTower size={13} /> 本地采集，按设备归档 <ArrowUpRight size={13} /></span></footer>
    </div>
  </div>;
}

function DeviceLayout() {
  const { name } = useParams();
  const { device, isPending, error, refetch } = useDevice(name);
  if (isPending) return <LoadingState />;
  if (error) return <ErrorState message={error.message} retry={() => void refetch()} />;
  if (!device) return <ErrorState title="设备不存在" message="设备可能已从注册表移除。请返回设备总览。" />;
  const base = `/devices/${encodeURIComponent(device.name)}`;
  return <><NavLink className="back-link" to="/"><ArrowLeft size={15} />设备总览</NavLink><div className="device-heading"><div><div className="eyebrow">DEVICE WORKSPACE</div><h1>{device.name}<StatusBadge online={device.online} /></h1><p className="mono">{device.proto.toUpperCase()} / {device.host}:{device.port}</p></div><span className="tag">{device.status?.version || "固件版本未知"}</span></div>
    <nav className="device-tabs" aria-label="设备页面">{[["", "运行中心", Activity], ["/logs", "事件日志", ScrollText], ["/slots", "槽位与服务", Boxes], ["/settings", "系统设置", Settings2]].map(([path, label, Icon]) => {
      const TabIcon = Icon as typeof Activity;
      return <NavLink key={String(path)} to={base + path} end><TabIcon size={16} />{String(label)}</NavLink>;
    })}</nav><Outlet context={device} /></>;
}

function Login({ onSuccess }: { onSuccess: () => void }) {
  const [error, setError] = useState("");
  const [busy, setBusy] = useState(false);
  const client = useQueryClient();
  return <Modal title="验证访问口令" onClose={() => {}}><form className="form-grid" onSubmit={async event => {
    event.preventDefault(); setBusy(true); setError("");
    const value = String(new FormData(event.currentTarget).get("token") || "");
    try { const state = await api.login(value); client.setQueryData(["state"], state); onSuccess(); }
    catch (cause) { setError((cause as Error).message); }
    finally { setBusy(false); }
  }}><p className="form-intro">输入启动 Web 服务时设置的访问口令。口令仅保存在当前浏览器会话。</p><label className="field"><span>访问口令</span><input name="token" type="password" required autoFocus autoComplete="current-password" /></label>{error && <p className="form-error" role="alert">{error}</p>}<button className="btn btn--primary" disabled={busy}>{busy ? "正在验证…" : "解锁控制台"}<ArrowUpRight size={16} /></button></form></Modal>;
}
