import { Area, AreaChart, CartesianGrid, ResponsiveContainer, Tooltip, XAxis, YAxis } from "recharts";

interface Props {
  data: Array<{ index: number; time: string; value: number | null }>;
  label: string;
  unit: string;
}

export default function ChartPlot({ data, label, unit }: Props) {
  const reducedMotion = window.matchMedia?.("(prefers-reduced-motion: reduce)").matches ?? false;
  return <ResponsiveContainer width="100%" height="100%"><AreaChart data={data} margin={{ top: 12, right: 12, bottom: 0, left: 0 }}><defs><linearGradient id="metric-fill" x1="0" y1="0" x2="0" y2="1"><stop offset="0%" stopColor="#2563eb" stopOpacity={0.14} /><stop offset="100%" stopColor="#2563eb" stopOpacity={0} /></linearGradient></defs><CartesianGrid stroke="#e5e9f0" vertical={false} /><XAxis dataKey="index" minTickGap={80} tickFormatter={index => data[Number(index)]?.time || ""} tick={{ fill: "#64748b", fontSize: 11 }} axisLine={false} tickLine={false} /><YAxis width={54} tick={{ fill: "#64748b", fontSize: 11 }} axisLine={false} tickLine={false} domain={[0, "auto"]} /><Tooltip labelFormatter={index => data[Number(index)]?.time} formatter={value => [`${Number(value).toFixed(1)} ${unit}`, label]} contentStyle={{ background: "#ffffff", border: "1px solid #d8dee8", borderRadius: 6, color: "#172033", boxShadow: "0 8px 24px rgba(15,23,42,.1)" }} /><Area dataKey="value" type="linear" stroke="#2563eb" strokeWidth={2} fill="url(#metric-fill)" connectNulls={false} isAnimationActive={!reducedMotion} animationDuration={220} animationEasing="ease-out" /></AreaChart></ResponsiveContainer>;
}
