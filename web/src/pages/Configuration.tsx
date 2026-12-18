import { useState } from "react";
import { useNavigate, useOutletContext } from "react-router-dom";
import { useQuery, useQueryClient } from "@tanstack/react-query";
import { AlertTriangle, ArrowRight, Check, RefreshCw, RotateCcw, Save, Trash2 } from "lucide-react";
import { api } from "../lib/api";
import { useUI } from "../components/UIProvider";
import { ConfirmDialog } from "../components/ConfirmDialog";
import { ErrorState, InlineNotice, LoadingState } from "../components/PageStates";
import { SectionHeading } from "../components/DataDisplay";
import { Tag } from "../components/Status";
import type { CommandInput, Device, SlotsResponse } from "../types";

const personaKey = /^(persona$|vdev\d\.|(?:cam|rtr|prt|lnx|u[1-4])\.)/;
const groups = [{ id: "log", label: "日志采集", prefix: /^(log\.|probe\.)/ }, { id: "perf", label: "性能与会话", prefix: /^(perf\.|sess\.|stack\.|ssh\.)/ }, { id: "net", label: "网络接口", prefix: /^(net\.|wifi\.|mgmt\.)/ }, { id: "ctl", label: "管理与凭据", prefix: /^(ctl\.|cred\.)/ }, { id: "advanced", label: "全部参数", prefix: /./ }];

export function Configuration({ mode }: { mode: "slots" | "settings" }) {
  const device = useOutletContext<Device>();
  const query = useQuery({ queryKey: ["configuration", device.name, mode], queryFn: async () => mode === "slots" ? api.slots(device.name) : { ...await api.cfg(device.name), personas: [], services: [], instances: [] } as SlotsResponse, staleTime: 30000 });
  return query.isPending ? <LoadingState label="正在读取设备配置；分页面板可能需要数秒…" /> : query.error ? <ErrorState message={query.error.message} retry={() => void query.refetch()} /> : <ConfigurationEditor key={`${device.name}-${mode}`} device={device} data={query.data} mode={mode} refresh={() => void query.refetch()} />;
}

function ConfigurationEditor({ device, data, mode, refresh }: { device: Device; data: SlotsResponse; mode: "slots" | "settings"; refresh: () => void }) {
  const { toast } = useUI();
  const client = useQueryClient();
  const navigate = useNavigate();
  const [draft, setDraft] = useState<Record<string, string>>({});
  const [group, setGroup] = useState(mode === "slots" ? "addresses" : "log");
  const [filter, setFilter] = useState("");
  const [busy, setBusy] = useState(false);
  const [error, setError] = useState("");
  const [confirm, setConfirm] = useState<"reboot" | "reset" | "delete" | null>(null);
  const [rebootNeeded, setRebootNeeded] = useState(false);
  const entries = Object.entries(data.cfg).filter(([key]) => mode === "slots" ? personaKey.test(key) : !personaKey.test(key));
  const changed = Object.entries(draft).filter(([key, value]) => value !== data.cfg[key]);
  const field = (key: string, label = key, options?: { value: string; label: string }[]) => {
    const secret = /(?:pass|psk|cred\.)/.test(key);
    const current = draft[key] ?? data.cfg[key] ?? "";
    const isBoolean = ["true", "false"].includes(String(data.cfg[key]));
    return <label className="field" key={key}><span>{label}{draft[key] != null && draft[key] !== data.cfg[key] && <i className="changed-dot" title="待保存" />}</span>{options ? <select value={current} onChange={event => setDraft({ ...draft, [key]: event.target.value })}>{!options.some(option => option.value === current) && <option value={current}>{current || "继承默认"}</option>}{options.map(option => <option key={option.value} value={option.value}>{option.label}</option>)}</select> : isBoolean ? <select value={current} onChange={event => setDraft({ ...draft, [key]: event.target.value })}><option value="true">启用 / true</option><option value="false">关闭 / false</option></select> : <input type={secret ? "password" : "text"} value={current} autoComplete={secret ? "new-password" : "off"} onChange={event => setDraft({ ...draft, [key]: event.target.value })} />}<small className="mono">{key}</small></label>;
  };
  const save = async () => {
    setBusy(true); setError("");
    const succeeded: string[] = [];
    try {
      for (const [key, value] of changed) { await api.command(device.name, { cmd: "set", key, value }); succeeded.push(key); }
      toast("ok", `已保存 ${succeeded.length} 项配置`); setRebootNeeded(true);
    } catch (cause) { setError(`已保存 ${succeeded.length} 项；${(cause as Error).message}。未保存的修改仍保留。`); }
    finally {
      if (succeeded.length) setRebootNeeded(true);
      setDraft(previous => Object.fromEntries(Object.entries(previous).filter(([key]) => !succeeded.includes(key))));
      await client.invalidateQueries({ queryKey: ["configuration", device.name] }); setBusy(false);
    }
  };
  const action = async (input: CommandInput) => {
    setBusy(true); setError("");
    try { await api.command(device.name, input); toast("ok", input.cmd === "reboot" ? "已发送重启命令" : "命令已执行"); setRebootNeeded(input.cmd !== "reboot"); await client.invalidateQueries({ queryKey: ["configuration", device.name] }); setConfirm(null); }
    catch (cause) { setError((cause as Error).message); }
    finally { setBusy(false); }
  };
  const namespaces = [...new Set(entries.map(([key]) => key.split(".")[0]).filter(key => key !== "persona" && !/^vdev/.test(key)))];
  const visible = entries.filter(([key]) => mode === "slots" ? group === "addresses" ? key === "persona" || /^vdev\d\./.test(key) : key.startsWith(`${group}.`) : (groups.find(item => item.id === group)?.prefix.test(key) ?? true)).filter(([key]) => key.toLowerCase().includes(filter.toLowerCase()));
  return <div className="configuration"><div className="view-toolbar"><span className="subtle">配置来自设备；修改会逐项写入 NVS。</span><button className="btn btn--secondary" onClick={refresh} disabled={busy || changed.length > 0}><RefreshCw size={15} />重新读取</button></div>{rebootNeeded && <InlineNotice tone="info">配置已保存。网络、槽位及服务等参数将在设备重启后生效。<button className="text-button" onClick={() => setConfirm("reboot")}>重启设备<ArrowRight size={14} /></button></InlineNotice>}{error && <InlineNotice tone="danger">{error}</InlineNotice>}
    <div className="config-layout"><nav className="config-nav" aria-label="配置分类">{mode === "slots" ? <><button className={group === "addresses" ? "active" : ""} onClick={() => setGroup("addresses")}>地址槽位</button>{namespaces.map(ns => <button key={ns} className={group === ns ? "active" : ""} onClick={() => setGroup(ns)}>{data.personas.find(p => p.ns === ns)?.id || ns}<small className="mono">{ns}</small></button>)}</> : groups.map(item => <button key={item.id} className={group === item.id ? "active" : ""} onClick={() => setGroup(item.id)}>{item.label}</button>)}</nav>
      <section className="panel-section config-panel"><SectionHeading title={mode === "slots" ? group === "addresses" ? "地址槽位" : data.personas.find(p => p.ns === group)?.id || group : groups.find(item => item.id === group)?.label || "设备配置"} description={mode === "slots" ? "主设备与虚拟地址可绑定独立身份，服务版本与端口按配置组合。" : "空字符串与默认值的含义由固件校验；敏感字段保持设备返回的遮罩。"} />
        {mode === "slots" && group !== "addresses" && <div className="preset-row"><span className="subtle">内置身份模板</span>{["recommended", "minimal", "full"].map(preset => <button key={preset} className="btn btn--secondary" disabled={busy || changed.length > 0} onClick={() => void action({ cmd: "preset", key: data.personas.find(p => p.ns === group)?.id, value: preset })}>{preset === "recommended" ? "恢复参考配置" : preset === "minimal" ? "使用最少服务" : "启用完整服务"}</button>)}</div>}
        <label className="field config-search"><span>筛选参数名称</span><input value={filter} onChange={event => setFilter(event.target.value)} placeholder="例如 port、host 或 perf" /></label>
        <div className="config-fields">{visible.map(([key]) => {
          const releaseKey = /\.(telnet|http|ssh|ftp|s[1-4])$/.test(key);
          const kind = /\.(telnet|http|ssh|ftp)$/.exec(key)?.[1];
          if (key === "persona" || /^vdev\d\.persona$/.test(key)) return field(key, key === "persona" ? "主设备身份" : key, [{ value: "", label: "继承默认 / 空" }, ...data.personas.map(p => ({ value: p.id, label: `${p.id}${p.enabled ? "" : "（未启用）"}` }))]);
          return field(key, key, releaseKey ? [{ value: "", label: "默认 / 关闭额外槽位" }, ...data.services.filter(service => !kind || service.kind === kind).map(service => ({ value: `${service.id}@${service.version}`, label: `${service.id}@${service.version} · ${service.kind}` }))] : undefined);
        })}</div>
        {!visible.length && <p className="subtle">没有匹配的配置项。</p>}
        <div className="save-bar"><span>{changed.length ? `${changed.length} 项待保存` : <><Check size={15} />配置未修改</>}</span><div className="button-row"><button className="btn btn--secondary" disabled={!changed.length || busy} onClick={() => setDraft({})}>放弃本次编辑</button><button className="btn btn--primary" disabled={!changed.length || busy} onClick={() => void save()}><Save size={16} />{busy ? "正在保存…" : "保存配置"}</button></div></div>
      </section></div>
    {mode === "slots" && <section className="panel-section"><SectionHeading title="解析后的服务实例" description="设备当前解析结果；保存配置后重新读取，实际监听变化需要重启。" /><div className="table-scroll"><table><thead><tr><th>身份</th><th>槽位</th><th>协议</th><th>实现 / 版本</th><th>端口</th></tr></thead><tbody>{data.instances.map((instance, i) => <tr key={`${instance.persona}-${instance.slot}-${i}`}><td>{instance.persona}</td><td className="mono">{instance.slot}</td><td><Tag>{instance.kind}</Tag></td><td className="mono">{instance.id}@{instance.version}</td><td className="mono">{instance.port}</td></tr>)}</tbody></table></div></section>}
    <section className="panel-section danger-zone"><SectionHeading title="设备操作" description="重启与重置会影响正在进行的会话。" /><div className="button-row"><button className="btn btn--secondary" disabled={busy} onClick={() => setConfirm("reboot")}><RotateCcw size={16} />重启设备</button>{mode === "settings" && <><button className="btn btn--danger" disabled={busy} onClick={() => setConfirm("reset")}><AlertTriangle size={16} />清除运行时配置</button><button className="btn btn--danger" disabled={busy} onClick={() => setConfirm("delete")}><Trash2 size={16} />移除注册设备</button></>}</div></section>
    {confirm && <ConfirmDialog title={confirm === "delete" ? "移除注册设备" : confirm === "reset" ? "清除运行时配置" : "重启设备"} confirmLabel={confirm === "delete" ? "移除设备" : confirm === "reset" ? "清除配置" : "执行重启"} description={<p>{confirm === "delete" ? "从本地注册表移除此设备，已有日志文件会保留。" : confirm === "reset" ? "清除设备的 NVS 运行时覆盖配置。重启后恢复编译时默认值，管理地址和密钥可能改变。" : "设备将断开当前会话，并应用已保存的重启生效配置。"}</p>} requireText={confirm === "reboot" ? undefined : device.name} busy={busy} onClose={() => setConfirm(null)} onConfirm={async () => {
      if (confirm !== "delete") return action({ cmd: confirm });
      setBusy(true);
      try { await api.deleteDevice(device.name); await client.invalidateQueries({ queryKey: ["state"] }); navigate("/"); toast("ok", "设备已移除"); }
      catch (cause) { setError((cause as Error).message); setConfirm(null); }
      finally { setBusy(false); }
    }} />}
  </div>;
}
