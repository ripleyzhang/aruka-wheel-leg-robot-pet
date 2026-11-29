import { TaskBoard } from "@/components/tasks/task-board";
import { Suspense } from "react";
export default function Home() { return <Suspense fallback={<p className="quiet">Loading task board…</p>}><TaskBoard /></Suspense>; }
