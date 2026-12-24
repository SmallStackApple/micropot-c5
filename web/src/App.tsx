import { lazy, Suspense, useEffect, useRef, useState } from "react";
import { Link, NavLink, Navigate, Outlet, Route, Routes, useLocation, useParams } from "react-router-dom";
import { Activity, ArrowLeft, Bell, Boxes, ChevronRight, Cpu, LockKeyhole, Menu, Plus, ScrollText, Settings2, X } from "lucide-react";
import { useQueryClient } from "@tanstack/react-query";
import { UIProvider, useUI, CollectorBadge } from "./components/UIProvider";
import { Modal } from "./components/Modal";
import { ErrorState, LoadingState } from "./components/PageStates";
import { StatusBadge } from "./components/Status";
import { useDevice, useStateQuery } from "./hooks/useDevices";
import { api, setToken } from "./lib/api";
import { formatClock } from "./lib/format";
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
  const location = useLocation();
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
  useEffect(() => { setMenu(false); }, [location.pathname]);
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
    <div className={`sidebar-backdrop ${menu ? "is-open" : ""}`} onClick={() => setMenu(false)} aria-hidden="true" />
    <aside ref={sidebar} className={`sidebar ${menu ? "is-open" : ""}`} aria-label="设备导航" role={menu ? "dialog" : undefined} aria-modal={menu || undefined}>
      <div className="sidebar__head"><NavLink to="/" className="brand" onClick={() => setMenu(false)}><span className="brand-mark" aria-hidden="true"><Cpu size={19} /></span><span>MicroPot<span className="brand-sub">C5 运维控制台</span></span></NavLink><button className="icon-button mobile-close" aria-label="关闭导航" onClick={() => setMenu(false)}><X size={19} /></button></div>
      <NavLink to="/" end className="nav-item" onClick={() => setMenu(false)}><Cpu size={17} />设备总览</NavLink>
      <div className="nav-label"><span>已注册设备</span><span>{state.data?.devices.length ?? "—"}</span></div>
      <nav className="device-nav">{state.data?.devices.map(device => <NavLink key={device.name} to={`/devices/${encodeURIComponent(device.name)}`} className="device-nav__item" onClick={() => setMenu(false)}>
        <span className={`status-dot ${device.online ? "online" : "offline"}`} /><span><strong>{device.name}</strong><small>{device.host}:{device.port}</small></span><ChevronRight size={14} />
      </NavLink>)}</nav>
      <button className="sidebar-add" onClick={() => { openAddDevice(); setMenu(false); }}><Plus size={16} />添加设备</button>
      <div className="sidebar-bottom"><CollectorBadge /><button className="text-button" onClick={onLock}><LockKeyhole size={14} />切换访问口令</button></div>
    </aside>
    <div ref={workspace} className="workspace">
      <header className="topbar">
        <div className="topbar__left"><button className="icon-button mobile-menu" aria-label="打开导航" aria-expanded={menu} onClick={() => setMenu(true)}><Menu size={20} /></button><Breadcrumb path={location.pathname} devices={state.data?.devices.map(device => device.name)} /></div>
        <div className="topbar__right">
          <label className="refresh-control"><span>刷新</span><select aria-label="状态刷新间隔" value={state.data?.poll_interval ?? 2} onChange={event => void changePollInterval(Number(event.target.value))}>{[1, 2, 5, 10].map(seconds => <option key={seconds} value={seconds}>{seconds} 秒</option>)}</select></label>
          <span className={`live-label ${state.isError ? "live-label--error" : state.isPending ? "live-label--pending" : ""}`}><span className={`status-dot ${state.isError || state.isPending ? "" : "online"}`} />{state.isError ? "连接中断" : state.isPending ? "正在连接" : "状态已同步"}</span>
          <button className="alert-button" aria-label="查看最近告警" onClick={openAlerts}><Bell size={18} /><span>{state.data?.alerts.length ?? "—"}</span></button>
        </div>
      </header>
      <main id="workspace" className="page-content" tabIndex={-1}><div className="route-enter" key={location.pathname}><Suspense fallback={<LoadingState />}><Outlet /></Suspense></div></main>
      <footer className="console-footer"><span>MicroPot-C5</span><span>本地管理服务 · 状态与日志按设备归档</span></footer>
    </div>
  </div>;
}

function Breadcrumb({ path, devices = [] }: { path: string; devices?: string[] }) {
  const segments = path.split("/").filter(Boolean);
  if (!segments.length) return <nav className="breadcrumb" aria-label="面包屑"><strong>设备总览</strong></nav>;
  const name = devices.find(device => encodeURIComponent(device) === segments[1]) || decodeURIComponent(segments[1] || "");
  const section: Record<string, string> = { logs: "事件日志", slots: "槽位与服务", settings: "系统设置" };
  return <nav className="breadcrumb" aria-label="面包屑"><Link to="/">设备总览</Link><span>/</span><Link to={`/devices/${encodeURIComponent(name)}`}>{name}</Link>{section[segments[2]] && <><span>/</span><strong>{section[segments[2]]}</strong></>}</nav>;
}

function DeviceLayout() {
  const { name } = useParams();
  const { device, isPending, error, refetch } = useDevice(name);
  if (isPending) return <LoadingState />;
  if (error) return <ErrorState message={error.message} retry={() => void refetch()} />;
  if (!device) return <ErrorState title="设备不存在" message="设备可能已从注册表移除。请返回设备总览。" />;
  const base = `/devices/${encodeURIComponent(device.name)}`;
  return <><Link className="back-link" to="/"><ArrowLeft size={14} />设备总览</Link><header className="device-heading"><div className="device-heading__title"><h1>{device.name}</h1><StatusBadge online={device.online} /></div><div className="device-heading__meta"><span className="mono">{device.proto.toUpperCase()} · {device.host}:{device.port}</span><span>固件 <strong className="mono">{device.status?.version || "未知"}</strong></span><span>最后在线 <time>{formatClock(device.last_seen)}</time></span></div></header>
    <nav className="device-tabs" aria-label="设备页面">{[["", "运行状态", Activity], ["/logs", "事件日志", ScrollText], ["/slots", "槽位与服务", Boxes], ["/settings", "系统设置", Settings2]].map(([path, label, Icon]) => {
      const TabIcon = Icon as typeof Activity;
      return <NavLink key={String(path)} to={base + path} end><TabIcon size={15} />{String(label)}</NavLink>;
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
  }}><p className="form-intro">输入启动 Web 服务时设置的访问口令。口令仅保存在当前浏览器会话。</p><label className="field"><span>访问口令</span><input name="token" type="password" required autoFocus autoComplete="current-password" /></label>{error && <p className="form-error" role="alert">{error}</p>}<button className="btn btn--primary" disabled={busy}>{busy ? "正在验证…" : "解锁控制台"}</button></form></Modal>;
}
