import { lazy, Suspense, useState } from "react";
import { Link, useOutletContext } from "react-router-dom";
import { useQuery, useQueryClient } from "@tanstack/react-query";
import { Activity, ArrowUpRight, Check, Cpu, Database, Plus, RefreshCw, Search, Send, Terminal, Thermometer } from "lucide-react";
import { useStateQuery } from "../hooks/useDevices";
import { useUI } from "../components/UIProvider";
import { EmptyState, ErrorState, InlineNotice, LoadingState } from "../components/PageStates";
import { MetricCard, SectionHeading } from "../components/DataDisplay";
import { StatusBadge, StatusIcon, Tag } from "../components/Status";
import { Modal } from "../components/Modal";
import { api } from "../lib/api";
import { eventTypeLabel, formatBytes, formatClock, formatEventTime, formatNumber, formatUptime } from "../lib/format";
import type { Device, PerfEvent } from "../types";
const ChartPlot = lazy(() => import("../components/ChartPlot"));
const PERF_INTERVAL_OPTIONS = [0, 500, 1000, 2000, 5000, 10000, 30000, 60000, 300000].map(value => ({
  value,
  label: value === 0 ? "关闭回报" : `每 ${Number((value / 1000).toFixed(3))} 秒`,
}));

export function Overview() {
  const state = useStateQuery();
  const { openAddDevice, openAlerts } = useUI();
  const [search, setSearch] = useState("");
  const [filter, setFilter] = useState("all");
  if (state.isPending) return <LoadingState label="正在连接本地控制台…" />;
  if (state.error) return <ErrorState message={state.error.message} retry={() => void state.refetch()} />;
  const devices = state.data.devices;
  const online = devices.filter(d => d.online).length;
  const collector = state.data.collector;
  const selected = devices.filter(d => (filter === "all" || d.online === (filter === "online")) && `${d.name} ${d.host}`.toLowerCase().includes(search.toLowerCase()));
  return <div className="overview-page">
    <header className="page-header overview-heading"><div><h1>设备总览</h1><p>已注册设备、采集链路及当前异常。</p></div><button className="btn btn--primary" onClick={openAddDevice}><Plus size={16} />添加设备</button></header>
    {collector.error && <InlineNotice tone="danger">采集器异常：{collector.error}</InlineNotice>}
    <section className="summary-strip" aria-label="运行摘要">
      <div><span>在线设备</span><strong className="mono">{online} <small>/ {devices.length}</small></strong><small>每 {state.data.poll_interval} 秒检查</small></div>
      <div><span>活动会话</span><strong className="mono">{formatNumber(devices.reduce((n, d) => n + (d.status?.sessions_active ?? d.status?.sessions ?? 0), 0))}</strong><small>最近一次管理快照</small></div>
      <div><span>已归档事件</span><strong className="mono">{formatNumber(collector.routed)}</strong><small>{collector.streaming ? "统一通道归属" : collector.enabled ? "当前采集生命周期" : "外部或兼容采集"}</small></div>
      <div className={collector.unmatched ? "summary-warn" : ""}><span>未归属事件</span><strong className="mono">{formatNumber(collector.unmatched)}</strong><small>{collector.unmatched ? "检查旧版日志源地址" : "无未归属事件"}</small></div>
    </section>
    <section className="panel-section device-list-panel"><SectionHeading title="设备列表" action={<span className="subtle">共 {devices.length} 台</span>} />
      <div className="list-toolbar"><div className="segmented" aria-label="设备状态筛选">{[["all", "全部"], ["online", "在线"], ["offline", "离线"]].map(([value, label]) => <button key={value} aria-pressed={filter === value} onClick={() => setFilter(value)}>{label}</button>)}</div><label className="search-field"><Search size={15} /><span className="sr-only">搜索设备名称或地址</span><input value={search} onChange={event => setSearch(event.target.value)} placeholder="搜索名称或 IP" /></label></div>
      {!devices.length ? <EmptyState title="添加第一台 MicroPot" description="准备设备的管理地址和 PSK，注册后即可查看状态与事件。" action={<button className="btn btn--primary" onClick={openAddDevice}>添加设备</button>} /> : selected.length ? <div className="table-scroll device-table-wrap"><table className="devices-table"><thead><tr><th>设备</th><th>状态</th><th>固件</th><th>会话</th><th>可用内存</th><th>运行时间</th><th>最后在线</th><th><span className="sr-only">操作</span></th></tr></thead><tbody>{selected.map(device => <tr key={device.name}>
        <td><Link className="device-name-link" to={`/devices/${encodeURIComponent(device.name)}`}>{device.name}<small className="mono">{device.host}:{device.port}</small></Link></td>
        <td><StatusBadge online={device.online} /></td><td className="mono">{device.status?.version || "—"}</td><td className="mono">{formatNumber(device.status?.sessions_active ?? device.status?.sessions)}</td><td className="mono">{formatBytes(device.status?.heap_free)}</td><td className="mono">{formatUptime(device.status?.uptime_s)}</td><td className="muted-cell">{formatClock(device.last_seen)}</td><td><Link className="row-open" aria-label={`查看设备 ${device.name}`} to={`/devices/${encodeURIComponent(device.name)}`}><ArrowUpRight size={15} /></Link></td>
      </tr>)}</tbody></table></div> : <EmptyState title="没有匹配的设备" description="尝试其他名称、地址或在线状态。" />}
    </section>
    <div className="overview-bottom__grid">
      <section className="panel-section"><SectionHeading title="日志采集" action={<Tag tone={collector.error ? "danger" : collector.streaming || collector.enabled ? "accent" : "default"}>{collector.error ? "采集异常" : collector.streaming ? "统一通道" : collector.enabled ? "兼容采集" : "外部采集"}</Tag>} /><dl className="data-list collector-details"><div><dt>采集模式</dt><dd>{collector.streaming ? "管理连接主动推送" : collector.enabled ? "旧版独立采集器" : "外部采集器"}</dd></div><div><dt>旧版监听地址</dt><dd className="mono">{collector.enabled && collector.host && collector.port ? `${collector.host}:${collector.port}` : "—"}</dd></div><div><dt>旧版传输协议</dt><dd className="mono">{collector.enabled ? collector.proto?.toUpperCase() || "—" : "—"}</dd></div><div><dt>日志目录</dt><dd className="mono">{collector.log_root || "—"}</dd></div></dl></section>
      <section className="panel-section"><SectionHeading title="最近告警" action={<button className="text-button" onClick={openAlerts}>查看全部<ArrowUpRight size={14} /></button>} />{state.data.alerts.length ? <ol className="compact-alerts">{state.data.alerts.slice(-3).reverse().map(alert => <li key={alert.id}><StatusIcon level={alert.level} /><div><strong>{alert.device}</strong><p>{alert.msg}</p></div><time>{new Date(alert.ts * 1000).toLocaleTimeString("zh-CN", { hour12: false })}</time></li>)}</ol> : <div className="quiet-state"><Check size={20} /><span>当前没有运行告警</span></div>}</section>
    </div>
  </div>;
}

export function Running() {
  const device = useOutletContext<Device>();
  const { toast } = useUI();
  const client = useQueryClient();
  const [busy, setBusy] = useState(false);
  const [perfBusy, setPerfBusy] = useState(false);
  const [tasksOpen, setTasksOpen] = useState(false);
  const cfg = useQuery({ queryKey: ["cfg", device.name], queryFn: () => api.cfg(device.name), staleTime: 30000 });
  const configuredPerf = cfg.data ? Number(cfg.data.cfg["perf.int_ms"] ?? "60000") : undefined;
  const perfInterval = configuredPerf != null && Number.isFinite(configuredPerf) ? configuredPerf : undefined;
  const perfRefetch = perfInterval === 0 ? 30000 : perfInterval == null ? 10000 : Math.max(2000, Math.min(perfInterval, 10000));
  const perfOptions = perfInterval != null && !PERF_INTERVAL_OPTIONS.some(option => option.value === perfInterval) ? [...PERF_INTERVAL_OPTIONS, { value: perfInterval, label: `每 ${Number((perfInterval / 1000).toFixed(3))} 秒` }].sort((a, b) => a.value - b.value) : PERF_INTERVAL_OPTIONS;
  const perf = useQuery({ queryKey: ["perf", device.name], queryFn: () => api.perf(device.name), refetchInterval: perfRefetch });
  const events = useQuery({ queryKey: ["recent-events", device.name], queryFn: () => api.logs(device.name), refetchInterval: 5000 });
  const s = device.status;
  const refresh = async () => {
    setBusy(true);
    try { await api.status(device.name); await client.invalidateQueries({ queryKey: ["state"] }); toast("ok", "设备快照已读取"); }
    catch (error) { toast("danger", "读取失败", (error as Error).message); }
    finally { setBusy(false); }
  };
  const test = async () => {
    setBusy(true);
    try { await api.command(device.name, { cmd: "log.test" }); await client.invalidateQueries({ queryKey: ["recent-events", device.name] }); toast("ok", "测试事件已发送", "采集器收到后会显示在最近事件中。"); }
    catch (error) { toast("danger", "发送失败", (error as Error).message); }
    finally { setBusy(false); }
  };
  const changePerfInterval = async (milliseconds: number) => {
    setPerfBusy(true);
    try {
      await api.command(device.name, { cmd: "set", key: "perf.int_ms", value: String(milliseconds) });
      await client.invalidateQueries({ queryKey: ["cfg", device.name] });
      await client.invalidateQueries({ queryKey: ["configuration", device.name] });
      await client.invalidateQueries({ queryKey: ["perf", device.name] });
      toast("ok", milliseconds ? `性能回报已设为每 ${Number((milliseconds / 1000).toFixed(3))} 秒` : "性能回报已关闭");
    } catch (error) { toast("danger", "设置失败", (error as Error).message); }
    finally { setPerfBusy(false); }
  };
  return <div className="running-page">
    {!device.online && <InlineNotice tone="warn">设备当前离线，显示最后一次快照。最后在线：{formatClock(device.last_seen)}。{device.last_error && ` ${device.last_error}`}</InlineNotice>}
    <div className="view-toolbar"><div className="endpoint-state"><span className={`status-dot ${device.online ? "online" : "offline"}`} /><strong>管理端点{device.online ? "可达" : "不可达"}</strong><span className="subtle">最后在线 {formatClock(device.last_seen)}</span></div><div className="button-row"><button className="btn btn--secondary" onClick={() => void refresh()} disabled={busy}><RefreshCw size={15} />读取快照</button><button className="btn btn--secondary" onClick={() => void test()} disabled={busy}><Send size={14} />发送测试事件</button><button className="btn btn--secondary" onClick={() => setTasksOpen(true)}><Terminal size={14} />读取任务快照</button><Link className="btn btn--secondary" to={`/devices/${encodeURIComponent(device.name)}/settings`}>配置参数</Link></div></div>
    <div className="metrics-grid"><MetricCard label="CPU 使用率" value={s?.cpu_pct_x10 == null ? "—" : `${(s.cpu_pct_x10 / 10).toFixed(1)}%`} detail={`${s?.cpu_mhz ?? "—"} MHz · ${s?.task_count ?? "—"} 个任务`} icon={<Cpu size={15} />} /><MetricCard label="内部可用内存" value={formatBytes(s?.heap_free)} detail={`历史最低 ${formatBytes(s?.heap_min)}`} icon={<Database size={15} />} /><MetricCard label="活动会话" value={formatNumber(s?.sessions_active ?? s?.sessions)} detail={`累计接入 ${formatNumber(s?.sessions_accepted)}`} icon={<Activity size={15} />} /><MetricCard label="设备温度" value={s?.temp_c_x10 == null || s.temp_c_x10 === -1270 ? "—" : `${(s.temp_c_x10 / 10).toFixed(1)}°C`} detail={`Wi-Fi RSSI ${s?.rssi ? `${s.rssi} dBm` : "—"}`} icon={<Thermometer size={15} />} /></div>
    <section className="panel-section trend-section"><SectionHeading title="性能趋势" description="来自 system.perf 事件；横轴为设备启动后的相对时间。" action={<div className="button-row"><label className="field field--inline"><span>回报间隔</span><select aria-label="性能回报间隔" value={perfInterval ?? ""} disabled={perfBusy || cfg.isPending || perfInterval == null} onChange={event => void changePerfInterval(Number(event.target.value))}>{perfInterval == null && <option value="">读取中…</option>}{perfOptions.map(option => <option key={option.value} value={option.value}>{option.label}</option>)}</select></label><Tag>{perf.data?.history.length ?? 0} 个采样点</Tag></div>} />{perf.error ? <ErrorState message={perf.error.message} retry={() => void perf.refetch()} /> : perf.isPending ? <LoadingState /> : <PerformanceChart history={perf.data.history} />}</section>
    <div className="running-columns"><section className="panel-section"><SectionHeading title="资源与连接明细" /><dl className="data-list">{[
      ["运行时间", formatUptime(s?.uptime_s)], ["重启原因", s?.reset_reason ?? "—"], ["最大连续内存", formatBytes(s?.heap_largest)], ["PSRAM 可用 / 最低", `${formatBytes(s?.psram_free)} / ${formatBytes(s?.psram_min)}`], ["wolfSSL 当前 / 峰值", `${formatBytes(s?.wolf_cur)} / ${formatBytes(s?.wolf_peak)}`], ["TCB 使用 / 上限", `${s?.tcb?.total ?? s?.tcbs ?? "—"} / ${s?.tcb?.cap ?? s?.tcb_cap ?? "—"}`], ["SYN_RECV / TIME_WAIT", `${s?.tcb?.syn_recv ?? "—"} / ${s?.tcb?.time_wait ?? "—"}`], ["SYN 接收 / 丢弃", `${formatNumber(s?.syn_rx)} / ${formatNumber(s?.syn_dropped)}`], ["重传 / 会话过载", `${formatNumber(s?.retransmits)} / ${formatNumber(s?.session_overloads)}`], ["日志队列 / 丢弃", `${formatNumber(s?.log_queued ?? device.logstats?.queued)} / ${formatNumber(s?.log_dropped ?? device.logstats?.dropped)}`], ["日志发送失败 / 重连", `${formatNumber(s?.log_send_failed)} / ${formatNumber(s?.log_reconnects)}`], ["统一日志 / 已订阅", s?.log_unified === undefined ? "—" : `${s.log_unified ? "是" : "否"} / ${s.log_stream ? "是" : "否"}`],
    ].map(([label, value]) => <div key={String(label)}><dt>{label}</dt><dd className="mono">{value}</dd></div>)}</dl></section>
      <section className="panel-section address-panel"><SectionHeading title="活动地址槽位" action={<span className="subtle">{s?.vdevs?.length ?? 0} 项</span>} /><div className="address-list">{s?.vdevs?.length ? s.vdevs.map((v, i) => <div key={`${v.ip}-${i}`}><span className="address-index mono">{String(i).padStart(2, "0")}</span><span><strong>{v.persona}</strong><small className="mono">{v.ip}</small></span><Tag>{v.ip === "primary" ? "主设备" : "虚拟地址"}</Tag></div>) : <p className="subtle">尚无地址快照</p>}</div></section></div>
    <section className="panel-section"><SectionHeading title="最近事件" action={<Link className="text-button" to={`/devices/${encodeURIComponent(device.name)}/logs`}>查看日志<ArrowUpRight size={14} /></Link>} />{events.error ? <InlineNotice>{events.error.message}</InlineNotice> : events.data?.events.length ? <div className="table-scroll"><table><thead><tr><th>时间 / 启动</th><th>事件</th><th>协议</th><th>来源</th><th>目标</th></tr></thead><tbody>{events.data.events.slice(-8).reverse().map((event, i) => <tr key={`${event.boot}-${event.seq}-${i}`} className={event.evt === "log.test" ? "test-event" : ""}><td className="mono">{formatEventTime(event)}</td><td><Tag tone={event.evt === "log.test" ? "accent" : "default"}>{eventTypeLabel(event)}</Tag></td><td>{event.proto || "—"}</td><td className="mono">{event.sip || "—"}</td><td className="mono">{event.dip || "—"}</td></tr>)}</tbody></table></div> : <EmptyState title="还没有事件" description="确认统一通道已连接，然后发送测试事件。" />}</section>
    {tasksOpen && <Tasks name={device.name} onClose={() => setTasksOpen(false)} />}
  </div>;
}

function PerformanceChart({ history }: { history: PerfEvent[] }) {
  const [metric, setMetric] = useState("heap_free");
  const series: Record<string, { label: string; unit: string; scale: number }> = { heap_free: { label: "内部可用内存", unit: "KB", scale: 1024 }, psram_free: { label: "PSRAM 可用", unit: "KB", scale: 1024 }, cpu_pct_x10: { label: "CPU 使用率", unit: "%", scale: 10 }, sessions: { label: "活动会话", unit: "", scale: 1 }, tcbs: { label: "TCB 数量", unit: "", scale: 1 }, wolf_cur: { label: "wolfSSL 分配", unit: "KB", scale: 1024 }, log_queued: { label: "日志队列", unit: "", scale: 1 }, temp_c_x10: { label: "设备温度", unit: "°C", scale: 10 } };
  const chosen = series[metric];
  const data = history.map((event, i) => ({ index: i, time: `b${event.boot ?? "?"} ${formatUptime((event.ts || 0) / 1000)}`, value: typeof event.data?.[metric] === "number" && !(metric === "temp_c_x10" && event.data[metric] === -1270) ? event.data[metric] / chosen.scale : null }));
  return <><div className="chart-toolbar"><label className="field field--inline"><span>指标</span><select value={metric} onChange={event => setMetric(event.target.value)}>{Object.entries(series).map(([key, value]) => <option key={key} value={key}>{value.label}</option>)}</select></label><span className="chart-legend"><i />{chosen.label} / {chosen.unit || "数量"}</span></div>{data.some(d => d.value != null) ? <div className="chart" role="img" aria-label={`${chosen.label}趋势，${data.length} 个采样点，最新值 ${data.at(-1)?.value?.toFixed(1) ?? "未知"} ${chosen.unit}`}><Suspense fallback={<LoadingState label="正在加载性能图表…" />}><ChartPlot key={metric} data={data} label={chosen.label} unit={chosen.unit} /></Suspense></div> : <EmptyState title="暂无此项性能记录" description="设备发送 system.perf 事件后显示趋势；旧固件缺少的指标显示为横线。" />}</>;
}

function Tasks({ name, onClose }: { name: string; onClose: () => void }) {
  const query = useQuery({ queryKey: ["tasks", name], queryFn: () => api.tasks(name), staleTime: 0 });
  return <Modal title="FreeRTOS 任务快照" variant="drawer" onClose={onClose}><p className="form-intro">运行时间为自启动以来的累计微秒；栈水位为最小剩余字节数。</p><button className="btn btn--secondary" disabled={query.isFetching} onClick={() => void query.refetch()}><RefreshCw size={15} />重新读取</button>{query.isPending ? <LoadingState /> : query.error ? <ErrorState message={query.error.message} /> : <div className="table-scroll"><table><thead><tr><th>任务</th><th>状态</th><th>优先级</th><th>栈水位 / B</th><th>累计 / μs</th></tr></thead><tbody>{(query.data.tasks || []).map((task, i) => <tr key={`${task.name}-${i}`}><td className="mono">{task.name}</td><td>{task.state}</td><td>{task.priority}</td><td className="mono">{formatNumber(task.stack_hwm)}</td><td className="mono">{formatNumber(task.runtime_us)}</td></tr>)}</tbody></table></div>}</Modal>;
}
