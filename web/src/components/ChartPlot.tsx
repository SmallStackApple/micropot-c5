import { Area, AreaChart, CartesianGrid, ResponsiveContainer, Tooltip, XAxis, YAxis } from "recharts";

interface Props {
  data: Array<{ index: number; time: string; value: number | null }>;
  label: string;
  unit: string;
}

export default function ChartPlot({ data, label, unit }: Props) {
  return <ResponsiveContainer width="100%" height="100%"><AreaChart data={data} margin={{ top: 16, right: 12, bottom: 0, left: 0 }}><defs><linearGradient id="metric-fill" x1="0" y1="0" x2="0" y2="1"><stop offset="0%" stopColor="#dafa9c" stopOpacity={0.19} /><stop offset="100%" stopColor="#dafa9c" stopOpacity={0} /></linearGradient></defs><CartesianGrid stroke="#2c302b" vertical={false} /><XAxis dataKey="index" minTickGap={80} tickFormatter={index => data[Number(index)]?.time || ""} tick={{ fill: "#a5aaa1", fontSize: 11 }} axisLine={false} tickLine={false} /><YAxis width={54} tick={{ fill: "#a5aaa1", fontSize: 11 }} axisLine={false} tickLine={false} domain={[0, "auto"]} /><Tooltip labelFormatter={index => data[Number(index)]?.time} formatter={value => [`${Number(value).toFixed(1)} ${unit}`, label]} contentStyle={{ background: "#20231f", border: "1px solid #44493f", borderRadius: 8 }} /><Area dataKey="value" type="linear" stroke="#dafa9c" strokeWidth={2} fill="url(#metric-fill)" connectNulls={false} isAnimationActive={false} /></AreaChart></ResponsiveContainer>;
}
