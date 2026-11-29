"use client";
import { useMemo, useState } from "react";
import { format, parseISO } from "date-fns";
import { CartesianGrid, Line, LineChart, ResponsiveContainer, Tooltip, XAxis, YAxis } from "recharts";
import { Activity, Droplets, Ruler, Thermometer, Wifi } from "lucide-react";
import { mockEvents, mockTelemetry } from "@/lib/mock";
import { dateTime } from "@/lib/format";
import type { LogLevel } from "@/types/domain";

const metrics = {
  temperature_c: { name:"Temperature", unit:"°C", source:"BME688", Icon:Thermometer, color:"#a77e72" },
  humidity_percent: { name:"Humidity", unit:"% RH", source:"BME688", Icon:Droplets, color:"#899bc2" },
  distance_mm: { name:"ToF Distance", unit:"mm", source:"VL53L1X", Icon:Ruler, color:"#89aa97" },
} as const;
type Metric = keyof typeof metrics;

export function RobotMonitor() {
  const [metric,setMetric] = useState<Metric>("temperature_c");
  const [range,setRange] = useState<24|168>(24);
  const [level,setLevel] = useState<LogLevel|"ALL">("ALL");
  const [module,setModule] = useState("ALL");
  const latest = mockTelemetry.at(-1);
  const history = useMemo(()=>mockTelemetry.slice(-range).map(row=>({ ...row, label:format(parseISO(row.recorded_at),range===24?"HH:mm":"MMM d") })),[range]);
  const logs = mockEvents.filter(e=>(level==="ALL"||e.level===level)&&(module==="ALL"||e.module===module)).sort((a,b)=>b.timestamp.localeCompare(a.timestamp));
  const modules = [...new Set(mockEvents.map(e=>e.module))].sort();
  return <><div className="mb-7"><p className="mb-2 text-xs font-semibold uppercase tracking-[.2em] text-[#967a9b]">Aruka · simulated device</p><h1 className="text-3xl font-semibold tracking-tight">Robot Monitor</h1><p className="quiet mt-2">Simulated connection · Last upload {latest ? dateTime(latest.received_at) : "Unavailable"} · Upload interval: 1 hour</p></div>
    <div className="mb-5 grid gap-4 sm:grid-cols-2 lg:grid-cols-4">
      {(Object.keys(metrics) as Metric[]).map(key=>{const m=metrics[key];const value=latest?.[key];return <section key={key} className="panel"><div className="flex items-center gap-2 text-sm text-muted-foreground"><m.Icon size={17} style={{color:m.color}}/>{m.name}</div><p className="mt-5 font-mono text-2xl font-semibold">{value == null ? "Unavailable" : <>{value}<span className="ml-1 text-sm font-normal text-muted-foreground">{m.unit}</span></>}</p><p className="mt-3 text-xs text-muted-foreground">{m.source} · simulated</p></section>})}
      <section className="panel"><div className="flex items-center gap-2 text-sm text-muted-foreground"><Wifi size={17} className="text-[#b59abb]"/>Wi-Fi IP Address</div><p className="mt-5 break-all font-mono text-xl font-semibold">{latest?.wifi_ip ?? "Unavailable"}</p><p className="mt-3 text-xs text-muted-foreground">ESP32 network stack · simulated</p></section>
    </div>
    <section className="panel mb-5"><div className="mb-6 flex flex-wrap items-center justify-between gap-3"><div><h2 className="flex items-center gap-2 text-lg font-semibold"><Activity size={19}/>Sensor history</h2><p className="quiet mt-1">One simulated snapshot per hour; missing readings appear as gaps.</p></div><div className="flex flex-wrap gap-2"><label className="sr-only" htmlFor="metric">Metric</label><select id="metric" className="field-control w-auto" value={metric} onChange={e=>setMetric(e.target.value as Metric)}>{(Object.keys(metrics) as Metric[]).map(k=><option key={k} value={k}>{metrics[k].name}</option>)}</select><label className="sr-only" htmlFor="range">Time range</label><select id="range" className="field-control w-auto" value={range} onChange={e=>setRange(Number(e.target.value) as 24|168)}><option value={24}>Last 24 hours</option><option value={168}>Last 7 days</option></select></div></div>
      {history.length ? <div className="h-72 w-full min-w-0" role="img" aria-label={`${metrics[metric].name} simulated history for ${range} hours`}><ResponsiveContainer width="100%" height="100%"><LineChart data={history} margin={{top:8,right:12,left:-22,bottom:4}}><CartesianGrid stroke="#ece9e5" vertical={false}/><XAxis dataKey="label" tick={{fontSize:11,fill:"#77747d"}} tickLine={false} interval={range===24?5:27}/><YAxis tick={{fontSize:11,fill:"#77747d"}} tickLine={false} domain={["auto","auto"]}/><Tooltip labelFormatter={(_, payload)=>payload?.[0]?.payload?.recorded_at ? dateTime(payload[0].payload.recorded_at) : ""} formatter={(value)=>[`${value} ${metrics[metric].unit}`,metrics[metric].name]} contentStyle={{borderRadius:12,border:"1px solid #e7e4e0",fontSize:12}}/><Line type="monotone" dataKey={metric} stroke={metrics[metric].color} strokeWidth={2} dot={false} connectNulls={false} isAnimationActive={false}/></LineChart></ResponsiveContainer></div> : <p className="quiet py-12 text-center">No telemetry available.</p>}
    </section>
    <section className="panel"><div className="mb-5 flex flex-wrap items-center justify-between gap-3"><div><h2 className="text-lg font-semibold">Runtime logs</h2><p className="quiet mt-1">Simulated events, independent of hourly telemetry.</p></div><div className="flex gap-2"><label className="sr-only" htmlFor="level">Log level</label><select id="level" className="field-control w-auto" value={level} onChange={e=>setLevel(e.target.value as LogLevel|"ALL")}><option value="ALL">All levels</option>{["DEBUG","INFO","WARN","ERROR"].map(x=><option key={x}>{x}</option>)}</select><label className="sr-only" htmlFor="module">Module</label><select id="module" className="field-control w-auto" value={module} onChange={e=>setModule(e.target.value)}><option value="ALL">All modules</option>{modules.map(x=><option key={x}>{x}</option>)}</select></div></div>
      <div className="max-h-80 overflow-auto rounded-xl border"><div className="min-w-[560px]">{logs.length ? logs.map(e=><details key={e.id} className="border-b px-4 py-3 text-xs last:border-b-0 open:bg-[#fcfbfa]"><summary className="grid cursor-pointer list-none grid-cols-[110px_55px_105px_1fr] gap-3 font-mono"><time className="text-muted-foreground" dateTime={e.timestamp}>{format(parseISO(e.timestamp),"MMM d HH:mm:ss")}</time><span className={e.level==="ERROR"?"text-red-700":e.level==="WARN"?"text-amber-700":"text-muted-foreground"}>{e.level}</span><span>{e.module}</span><span className="font-sans text-sm">{e.message}</span></summary>{e.metadata && <pre className="mt-3 overflow-auto pl-3 text-muted-foreground">{JSON.stringify(e.metadata,null,2)}</pre>}</details>) : <p className="quiet p-8 text-center">No logs match these filters.</p>}</div></div>
    </section>
  </>;
}
