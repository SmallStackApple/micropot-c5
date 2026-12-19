export type AlertLevel = "ok" | "info" | "warn" | "danger";

export interface DeviceStatus {
  uptime_s?: number;
  boot?: number;
  reset_reason?: string | number;
  version?: string;
  heap_free?: number;
  heap_min?: number;
  heap_largest?: number;
  psram_free?: number;
  psram_min?: number;
  cpu_pct_x10?: number;
  cpu_mhz?: number;
  task_count?: number;
  sessions_active?: number;
  sessions?: number;
  sessions_accepted?: number;
  session_overloads?: number;
  wolf_cur?: number;
  wolf_peak?: number;
  wolf_allocs?: number;
  log_dropped?: number;
  log_queued?: number;
  log_send_failed?: number;
  log_reconnects?: number;
  log_unified?: number;
  log_stream?: number;
  syn_rx?: number;
  syn_dropped?: number;
  retransmits?: number;
  rssi?: number;
  temp_c_x10?: number;
  tcbs?: number;
  tcb_cap?: number;
  tcb?: {
    total?: number;
    cap?: number;
    estab?: number;
    syn_recv?: number;
    time_wait?: number;
  };
  vdevs?: Array<{ ip: string; persona: string }>;
  [key: string]: unknown;
}

export interface Device {
  name: string;
  host: string;
  event_host: string;
  port: number;
  proto: "stream" | "udp" | "tcp";
  logs: string;
  online: boolean;
  status: DeviceStatus | null;
  logstats: { dropped?: number; queued?: number } | null;
  last_error: string | null;
  last_seen: number | null;
}

export interface DeviceAlert {
  id: number;
  ts: number;
  level: AlertLevel;
  device: string;
  msg: string;
}

export interface CollectorState {
  enabled: boolean;
  streaming?: boolean;
  routed: number;
  unmatched: number;
  log_root: string;
  host?: string;
  port?: number;
  proto?: string;
  error?: string | null;
}

export interface StateResponse {
  ok: true;
  devices: Device[];
  alerts: DeviceAlert[];
  collector: CollectorState;
  poll_interval: number;
  now: number;
}

export interface PerfEvent {
  ts?: number;
  boot?: number;
  seq?: number;
  proto?: string;
  evt?: string;
  data?: Record<string, number>;
}

export interface MicroPotEvent {
  v?: number;
  ts?: number;
  boot?: number;
  seq?: number;
  sid?: number;
  evt?: string;
  proto?: string;
  persona?: string;
  sip?: string;
  sport?: number;
  dip?: string;
  dport?: number;
  data?: Record<string, unknown>;
}

export interface PerfResponse {
  ok: true;
  perf: PerfEvent | null;
  history: PerfEvent[];
  file: string | null;
}

export interface LogsResponse {
  ok: true;
  files: string[];
  file: string;
  events: MicroPotEvent[];
  offset: number;
  size: number;
  eof: boolean;
  previous?: number | null;
  prev_offset?: number | null;
}

export interface Persona {
  ns: string;
  id: string;
  brand?: string;
  hostname?: string;
  wire?: string;
  enabled: boolean;
  custom?: boolean;
}

export interface ServiceRelease {
  kind: "telnet" | "http" | "ssh" | "ftp";
  id: string;
  version?: string;
  port?: number;
  multi?: boolean;
  engine?: string;
}

export interface ServiceInstance {
  persona: string;
  slot: number;
  kind: ServiceRelease["kind"];
  id: string;
  version?: string;
  port: number;
  engine?: string;
}

export interface SlotsResponse {
  ok: true;
  cfg: Record<string, string>;
  personas: Persona[];
  services: ServiceRelease[];
  instances: ServiceInstance[];
}

export interface DeviceInput {
  name: string;
  host: string;
  event_host?: string;
  port?: number;
  proto?: "stream" | "udp" | "tcp";
  psk?: string;
  logs?: string;
}

export interface CommandInput {
  cmd: "set" | "unset" | "reset" | "reboot" | "log.test" | "preset";
  key?: string;
  value?: string;
}

export interface TaskInfo {
  name: string;
  state?: string;
  priority?: number;
  stack_hwm?: number;
  runtime_us?: number;
  [key: string]: unknown;
}
