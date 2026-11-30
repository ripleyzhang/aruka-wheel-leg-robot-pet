import { TaskBoardLive } from "@/components/tasks/task-board-live";
import { Suspense } from "react";
export default function Home() { return <Suspense fallback={<p className="quiet">Loading task board…</p>}><TaskBoardLive /></Suspense>; }
