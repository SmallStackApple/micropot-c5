import { useState } from "react";
import { useOutletContext } from "react-router-dom";
import { useQuery, useQueryClient } from "@tanstack/react-query";
import { Download, Pause, Play, RefreshCw, Search } from "lucide-react";
import { api } from "../lib/api";
import { eventSummary, eventTone, eventTypeLabel, formatEventTime, formatNumber } from "../lib/format";
import { EmptyState, ErrorState, InlineNotice, LoadingState } from "../components/PageStates";
import { Tag } from "../components/Status";
import { Modal } from "../components/Modal";
import { useUI } from "../components/UIProvider";
import type { Device, LogsResponse, MicroPotEvent } from "../types";

export function Logs() {
  const device = useOutletContext<Device>();
  return <LogReader key={device.name} name={device.name} />;
}

function LogReader({ name }: { name: string }) {
  const client = useQueryClient();
  const { toast } = useUI();
  const [file, setFile] = useState("");
  const [paused, setPaused] = useState(false);
  const [search, setSearch] = useState("");
  const [protocol, setProtocol] = useState("");
  const [selected, setSelected] = useState<MicroPotEvent | null>(null);
  const [exporting, setExporting] = useState(false);
  const queryKey = ["logs", name, file];
  const query = useQuery({ queryKey, queryFn: async () => {
    const previous = client.getQueryData<LogsResponse>(queryKey);
    let next: LogsResponse;
    try { next = await api.logs(name, { file: file || undefined, after: previous?.offset }); }
    catch (error) {
      if (previous && /beyond end|unknown log file/.test((error as Error).message)) return api.logs(name, { file: file || undefined });
      throw error;
    }
    if (previous && previous.file === next.file && next.offset >= previous.offset) return { ...next, events: [...previous.events, ...next.events].slice(-2000) };
    // Midnight rotation: an offset from yesterday must not skip today's prefix.
    if (previous && previous.file !== next.file) return api.logs(name, { file: next.file, after: 0 });
    return next;
  }, refetchInterval: paused ? false : 3000, retry: 1 });
  const events = (query.data?.events || []).filter(event => (!protocol || event.proto === protocol) && (!search || `${event.evt} ${event.sip} ${event.dip} ${event.persona} ${eventSummary(event)}`.toLowerCase().includes(search.toLowerCase())));
  const exportLog = async (format: "jsonl" | "csv") => {
    if (!query.data?.file) return;
    setExporting(true);
    try { await api.export(name, query.data.file, format); }
    catch (error) { toast("danger", "日志导出失败", (error as Error).message); }
    finally { setExporting(false); }
  };
  return <section className="panel-section logs-panel"><div className="section-heading"><div><h2>事件日志</h2><p>最多保留最近 2,000 条已读取记录；导出包含整个文件。</p></div><div className="button-row"><button className="btn btn--secondary" disabled={exporting || !query.data?.file} onClick={() => void exportLog("jsonl")}><Download size={15} />导出 JSONL</button><button className="btn btn--secondary" disabled={exporting || !query.data?.file} onClick={() => void exportLog("csv")}>导出 CSV</button></div></div>
    <div className="log-filters"><label className="field"><span>日志文件</span><select value={file} onChange={event => setFile(event.target.value)}><option value="">最新文件</option>{query.data?.files.map(item => <option key={item}>{item}</option>)}</select></label><label className="field"><span>协议</span><select value={protocol} onChange={event => setProtocol(event.target.value)}><option value="">全部协议</option>{["system", "telnet", "http", "ssh", "ftp", "tcp", "log"].map(item => <option key={item}>{item}</option>)}</select></label><label className="field"><span>搜索事件、IP 或内容</span><span className="search-field"><Search size={16} /><input value={search} onChange={event => setSearch(event.target.value)} placeholder="事件名称、来源 IP…" /></span></label></div>
    <div className="log-status"><span className="mono">{formatNumber(events.length)} 条匹配 · {query.data?.file || "无日志文件"}</span><div className="button-row"><button className="text-button" onClick={() => setPaused(!paused)}>{paused ? <Play size={14} /> : <Pause size={14} />}{paused ? "继续跟随" : "暂停跟随"}</button><button className="icon-button" aria-label="刷新日志" disabled={query.isFetching} onClick={() => void query.refetch()}><RefreshCw size={16} /></button></div></div>
    {query.isPending ? <LoadingState /> : query.error && !query.data ? <ErrorState message={query.error.message} retry={() => void query.refetch()} /> : <>{query.error && <InlineNotice>{query.error.message}，保留已读取记录。</InlineNotice>}{events.length ? <div className="table-scroll"><table className="events-table"><thead><tr><th>时间 / 启动</th><th>事件</th><th>来源 → 目标</th><th>数据</th><th><span className="sr-only">详情</span></th></tr></thead><tbody>{[...events].reverse().map((event, i) => <tr key={`${event.boot}-${event.seq}-${i}`}><td className="mono">{formatEventTime(event)}</td><td><Tag tone={eventTone(event) === "info" ? "accent" : eventTone(event) as "default" | "danger" | "warn"}>{eventTypeLabel(event)}</Tag></td><td className="mono">{event.sip || "—"}{event.sport ? `:${event.sport}` : ""}<br /><span className="subtle">→ {event.dip || "—"}{event.dport ? `:${event.dport}` : ""}</span></td><td className="event-summary"><span>{eventSummary(event)}</span></td><td><button className="text-button" onClick={() => setSelected(event)}>查看详情</button></td></tr>)}</tbody></table></div> : <EmptyState title={search || protocol ? "没有匹配的事件" : "还没有日志记录"} description={search || protocol ? "调整搜索内容或协议筛选。" : "检查统一通道连接；旧版模式还需检查日志目标和源 IP。"} />}</>}
    {selected && <Modal title="事件详情" variant="drawer" onClose={() => setSelected(null)}><dl className="data-list"><div><dt>事件</dt><dd>{eventTypeLabel(selected)}</dd></div><div><dt>时间</dt><dd className="mono">{formatEventTime(selected)}</dd></div><div><dt>会话 / 序号</dt><dd className="mono">{selected.sid ?? "—"} / {selected.seq ?? "—"}</dd></div></dl><pre className="json-view">{JSON.stringify(selected, null, 2)}</pre></Modal>}
  </section>;
}
