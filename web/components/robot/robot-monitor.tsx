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
    <div className="flex items-center justify-between gap-4 py-3 text-sm">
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
    refetchInterval: 5000,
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
      <section className="panel max-w-xl" aria-label="Module status">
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
                return <ModuleStatus key={key} label={label}
                  on={!staleDetection && (state === "READY" || state === "ACTIVE")} />;
              })}
            </dl>
          </>
        )}
      </section>
      {fresh ? <DetectionStatus snapshot={fresh} age={age} expired={expired} />
        : snapshot?.detection && <p role="status" className="quiet mt-4 text-sm">Detection report is stale.</p>}
    </>
  );
}
