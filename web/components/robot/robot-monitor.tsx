"use client";

import { useEffect, useState } from "react";
import { useQuery } from "@tanstack/react-query";
import { api } from "@/lib/api/client";
import type { MonitorSnapshot } from "@/lib/device/validation";

type Status = {
  snapshot: (MonitorSnapshot & {freshness: "fresh" | "stale"}) | null;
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

export function RobotMonitor() {
  const [clock, setClock] = useState(0);
  useEffect(() => {
    const timer = window.setInterval(() => setClock(Date.now()), 5000);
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
                return <ModuleStatus key={key} label={label} on={state === "READY" || state === "ACTIVE"} />;
              })}
            </dl>
          </>
        )}
      </section>
    </>
  );
}
