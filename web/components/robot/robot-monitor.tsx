"use client";

import { useEffect, useState } from "react";
import { useQuery } from "@tanstack/react-query";
import { api } from "@/lib/api/client";
import type { MonitorSnapshot } from "@/lib/device/validation";

type Status = {
  snapshot: (MonitorSnapshot & {freshness: "fresh" | "stale"; received_at: string}) | null;
};

const components = [
  ["camera", "Camera"],
  ["object_detector", "Object Detector"],
  ["vl53l5cx", "VL53L5CX"],
  ["rgb", "RGB LED"],
  ["pan_servo", "Pan Servo"],
  ["tilt_servo", "Tilt Servo"],
  ["mcp23017", "MCP23017"],
  ["pca9685", "PCA9685"],
  ["chassis_motor_controller", "Chassis Motor Controller"],
] as const;

function ModuleStatus({label, on}: {label: string; on: boolean}) {
  return (
    <div className="flex items-center justify-between gap-3 py-2.5 text-sm">
      <dt>{label}</dt>
      <dd className="flex items-center gap-2 text-muted-foreground">
        <span aria-hidden="true" className={`size-2 rounded-full ${on ? "bg-emerald-500" : "bg-red-500"}`} />
        {on ? "On" : "Off"}
      </dd>
    </div>
  );
}

const detectorMessages = {
  off: "Off",
  waiting: "Waiting for a result",
  failure: "Detector or camera failed",
  stale: "Result is stale or the camera disconnected",
};

type Snapshot = NonNullable<Status["snapshot"]>;
const TOF_MAX_AGE_MS = 8000;
// ST's upright scene orientation puts raw zone 0 at the top right (UM2884 Fig. 3).
const tofZones = [3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12];
const tofBands = [
  ["<40 cm", "border-red-200 bg-red-100 text-red-900"],
  ["40–80 cm", "border-amber-200 bg-amber-100 text-amber-900"],
  [">80 cm", "border-emerald-200 bg-emerald-100 text-emerald-900"],
  ["No valid reading", "border-neutral-200 bg-neutral-100 text-neutral-500"],
] as const;

function TofStatus({snapshot, fresh, clock}: {snapshot: Snapshot | null | undefined; fresh: boolean; clock: number}) {
  const report = snapshot?.tof;
  const age = snapshot && report?.state === "active"
    ? report.age_ms + Math.max(0, clock - Date.parse(snapshot.received_at)) : 0;
  const active = report?.state === "active" && fresh && age <= TOF_MAX_AGE_MS;
  const distances = active ? tofZones.map(zone => report.distance_mm[zone]) : tofZones.map(() => null);
  const nearest = distances.reduce<number | null>((min, distance) =>
    distance === null ? min : min === null ? distance : Math.min(min, distance), null);
  const message = active ? nearest === null ? "No valid targets" : `Nearest ${nearest / 10} cm`
    : report?.state === "active" || (report && !fresh) ? "Readings are stale"
      : report?.state === "fault" ? "Sensor fault"
        : report?.state === "waiting" ? "Waiting for the first reading"
          : report?.state === "off" ? "ToF is off" : "No ToF report yet";

  return (
    <section className="panel min-w-0" aria-labelledby="tof-title">
      <h2 id="tof-title" className="text-lg font-semibold">Front Distance</h2>
      <div className="mt-2 flex flex-wrap items-baseline justify-between gap-x-4 gap-y-1">
        <p className="font-medium">{message}</p>
        {active && <p className="quiet text-sm">Updated {(age / 1000).toFixed(1)} s ago</p>}
      </div>
      <div className="mt-4 max-w-lg">
        <div className="mb-2 flex justify-between text-xs text-muted-foreground" aria-hidden="true">
          <span>Left</span><span>Right</span>
        </div>
        <div className="grid grid-cols-4 gap-2" role="group" aria-label="4 by 4 forward distance grid">
          {distances.map((distance, index) => {
            const band = distance === null ? 3 : distance < 400 ? 0 : distance <= 800 ? 1 : 2;
            const isNearest = distance !== null && distance === nearest;
            return (
              <div key={index} role="img"
                aria-label={`Row ${Math.floor(index / 4) + 1}, column ${index % 4 + 1}: ${distance === null ? "no valid reading" : `${distance / 10} centimeters`}`}
                className={`flex min-h-12 items-center justify-center gap-0.5 rounded-lg border px-1 text-sm font-semibold tabular-nums sm:aspect-[2/1] sm:text-base ${tofBands[band][1]} ${isNearest ? "ring-1 ring-inset ring-current" : ""}`}>
                {distance === null ? "—" : <>{distance / 10}<span className="text-[10px] font-normal sm:text-xs">cm</span></>}
              </div>
            );
          })}
        </div>
        <ul className="mt-4 flex flex-wrap gap-x-4 gap-y-2 text-xs text-muted-foreground" aria-label="Distance legend">
          {tofBands.map(([label, color]) => <li key={label} className="flex items-center gap-1.5">
            <span className={`size-3 rounded-sm border ${color}`} aria-hidden="true" />{label}
          </li>)}
        </ul>
      </div>
    </section>
  );
}

function detectionAge(snapshot: Snapshot, clock: number) {
  const report = snapshot.detection;
  return report && "age_ms" in report
    ? report.age_ms + Math.max(0, clock - Date.parse(snapshot.received_at)) : 0;
}

function DetectionStatus({snapshot, age, expired}: {snapshot: Snapshot; age: number; expired: boolean}) {
  const report = snapshot.detection;
  if (!report) return null;
  const result = "objects" in report && !expired ? report : null;
  const message = "objects" in report
    ? expired ? detectorMessages.stale : report.objects.length ? `${report.objects.length} detected` : "No objects detected"
    : detectorMessages[report.state];
  const resources = snapshot.resources;

  return (
    <section className="panel mt-4 max-w-xl" aria-label="Object detection details">
      <h2 className="text-lg font-semibold">Object Detection</h2>
      <p className="quiet text-sm">{report.source === "static" ? "Static image" : "Camera"} · {message}</p>
      {result && (
        <>
          <p className="my-2 text-sm">
            Inference {result.latency_ms} ms · Result age {(age / 1000).toFixed(1)} s
          </p>
          {result.objects.length > 0 && (
            <div className="overflow-x-auto">
              <table className="w-full text-left text-sm">
                <thead><tr><th>Object</th><th>Confidence</th><th>Box (px)</th><th>Center (px)</th></tr></thead>
                <tbody>
                  {result.objects.map(({label, confidence, box: [x1, y1, x2, y2]}, index) => (
                    <tr key={index} className="border-t">
                      <td>{label}</td><td>{(confidence * 100).toFixed(1)}%</td>
                      <td>({x1}, {y1})–({x2}, {y2})</td>
                      <td>({(x1 + x2) / 2}, {(y1 + y2) / 2})</td>
                    </tr>
                  ))}
                </tbody>
              </table>
            </div>
          )}
        </>
      )}
      <p className="mt-2 text-xs text-muted-foreground">
        Free / largest block (KiB) · Internal {(resources.internal_free / 1024).toFixed(1)} /
        {" "}{(resources.internal_largest / 1024).toFixed(1)} · DMA {(resources.dma_free / 1024).toFixed(1)} /
        {" "}{(resources.dma_largest / 1024).toFixed(1)} · PSRAM free {(resources.psram_free / 1024).toFixed(1)}
      </p>
    </section>
  );
}

export function RobotMonitor() {
  const [clock, setClock] = useState(0);
  useEffect(() => {
    const timer = window.setInterval(() => setClock(Date.now()), 1000);
    return () => window.clearInterval(timer);
  }, []);

  const status = useQuery({
    queryKey: ["robot", "status"],
    queryFn: () => api<Status>("/api/robot/status"),
    refetchInterval: query => query.state.data?.snapshot?.tof?.state === "active" ? 2000 : 5000,
    refetchIntervalInBackground: false,
  });
  const snapshot = status.data?.snapshot;
  // React Query can pause refetches when the browser loses connectivity.
  const fresh = !status.isError && clock - status.dataUpdatedAt <= 30000
    && snapshot?.freshness === "fresh" ? snapshot : null;

  const age = fresh ? detectionAge(fresh, clock) : 0;
  const report = fresh?.detection;
  const expired = report && "completed_ms" in report
    ? age - (report.completed_ms - report.capture_ms) > (report.source === "static" ? 30000 : 12000)
    : false;

  return (
    <>
      <h1 className="mb-7 text-3xl font-semibold tracking-tight">Robot Monitor</h1>
      <div className="grid items-start gap-4 md:grid-cols-[minmax(0,1fr)_minmax(14rem,18rem)]">
        <TofStatus snapshot={snapshot} fresh={Boolean(fresh)} clock={clock} />
        <section className="panel min-w-0" aria-labelledby="module-status-title">
          <h2 id="module-status-title" className="mb-2 text-lg font-semibold">Connection Status</h2>
          {status.isPending ? (
            <p role="status" className="quiet text-sm">Checking device…</p>
          ) : (
            <>
              {!fresh && (
                <p role="status" className="quiet mb-2 text-sm">
                  No recent device report. Off means the module is currently unconfirmed.
                </p>
              )}
              {fresh?.simulated && <p className="mb-2 text-sm text-amber-700">Simulated device</p>}
              <dl className="divide-y">
                <ModuleStatus label="Wi-Fi" on={fresh?.wifi_state === "CONNECTED"} />
                {components.map(([key, label]) => {
                  const state = fresh?.components?.[key];
                  const staleDetection = expired && (key === "camera" || key === "object_detector");
                  const tof = fresh?.tof;
                  const staleTof = key === "vl53l5cx" && fresh && tof?.state === "active" &&
                    tof.age_ms + Math.max(0, clock - Date.parse(fresh.received_at)) > TOF_MAX_AGE_MS;
                  return <ModuleStatus key={key} label={label}
                    on={!staleDetection && !staleTof && (state === "READY" || state === "ACTIVE")} />;
                })}
              </dl>
            </>
          )}
        </section>
      </div>
      {fresh ? <DetectionStatus snapshot={fresh} age={age} expired={expired} />
        : snapshot?.detection && <p role="status" className="quiet mt-4 text-sm">Detection report is stale.</p>}
    </>
  );
}
