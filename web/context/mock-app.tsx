"use client";
import { createContext, useContext, useReducer } from "react";
import { mockRewards, mockTasks } from "@/lib/mock";
import type { Reward, Task, TaskCategory } from "@/types/domain";

type TaskInput = Omit<Task, "id" | "sort_order">;
type RewardInput = Pick<Reward, "title" | "points_cost">;
type State = { tasks: Task[]; rewards: Reward[]; points: number };
type Action =
  | { type:"saveTask"; input:TaskInput; id?:string }
  | { type:"deleteTask" | "startTask" | "completeTask" | "deleteReward" | "redeemReward"; id:string }
  | { type:"moveTask"; id:string; category:TaskCategory; beforeId?:string }
  | { type:"saveReward"; input:RewardInput; id?:string };
interface AppState extends State {
  saveTask: (input: TaskInput, id?: string) => void;
  deleteTask: (id: string) => void;
  startTask: (id: string) => void;
  completeTask: (id: string) => void;
  moveTask: (id: string, category: TaskCategory, beforeId?: string) => void;
  saveReward: (input: RewardInput, id?: string) => void;
  deleteReward: (id: string) => void;
  redeemReward: (id: string) => void;
}
const Context = createContext<AppState | null>(null);
const nextOrder = (items: { sort_order: number }[]) => Math.max(-1, ...items.map(x => x.sort_order)) + 1;
function reducer(state: State, action: Action): State {
  const { tasks, rewards, points } = state;
  switch (action.type) {
    case "saveTask": {
      const { input, id } = action;
      if (!id) return { ...state, tasks:[...tasks, { ...input, id:crypto.randomUUID(), sort_order:nextOrder(tasks.filter(t=>t.category===input.category)) }] };
      const original = tasks.find(t=>t.id===id);
      if (!original) return state;
      const updated = { ...original, ...input, reward_points:original.status==="completed" ? original.reward_points : input.reward_points, status:original.status==="completed" ? original.status : input.status, sort_order:original.category===input.category ? original.sort_order : nextOrder(tasks.filter(t=>t.category===input.category)) };
      return { ...state, tasks:tasks.map(t=>t.id===id?updated:t) };
    }
    case "deleteTask": return { ...state, tasks:tasks.filter(t=>t.id!==action.id) };
    case "startTask": {
      if (tasks.find(t=>t.id===action.id)?.status!=="pending") return state;
      return { ...state, tasks:tasks.map(t=>t.id===action.id ? {...t,status:"in_progress"} : t.status==="in_progress" ? {...t,status:"pending"} : t) };
    }
    case "completeTask": {
      const task=tasks.find(t=>t.id===action.id);
      if (!task || task.status==="completed") return state;
      return { ...state, points:points+task.reward_points, tasks:tasks.map(t=>t.id===action.id?{...t,status:"completed"}:t) };
    }
    case "moveTask": {
      const task=tasks.find(t=>t.id===action.id);
      if (!task || (action.beforeId===task.id && task.category===action.category)) return state;
      const siblings=tasks.filter(t=>t.category===action.category && t.id!==task.id).sort((a,b)=>a.sort_order-b.sort_order);
      const index=action.beforeId ? siblings.findIndex(t=>t.id===action.beforeId) : -1;
      siblings.splice(index<0?siblings.length:index,0,{...task,category:action.category});
      const reordered=new Map(siblings.map((t,i)=>[t.id,{...t,sort_order:i}]));
      return {...state,tasks:tasks.map(t=>reordered.get(t.id)??t)};
    }
    case "saveReward": return { ...state, rewards:action.id ? rewards.map(r=>r.id===action.id?{...r,...action.input}:r) : [...rewards,{...action.input,id:crypto.randomUUID(),status:"available",sort_order:nextOrder(rewards)}] };
    case "deleteReward": return {...state,rewards:rewards.filter(r=>r.id!==action.id)};
    case "redeemReward": {
      const reward=rewards.find(r=>r.id===action.id);
      if (!reward || reward.status!=="available" || points<reward.points_cost) return state;
      return {...state,points:points-reward.points_cost,rewards:rewards.map(r=>r.id===action.id?{...r,status:"redeemed"}:r)};
    }
  }
}
export function MockAppProvider({ children }: { children: React.ReactNode }) {
  const [state, dispatch] = useReducer(reducer,{ tasks:mockTasks, rewards:mockRewards, points:45 });
  const value: AppState = {
    ...state,
    saveTask:(input,id)=>dispatch({type:"saveTask",input,id}),
    deleteTask:id=>dispatch({type:"deleteTask",id}), startTask:id=>dispatch({type:"startTask",id}),
    completeTask:id=>dispatch({type:"completeTask",id}),
    moveTask:(id,category,beforeId)=>dispatch({type:"moveTask",id,category,beforeId}),
    saveReward:(input,id)=>dispatch({type:"saveReward",input,id}),
    deleteReward:id=>dispatch({type:"deleteReward",id}), redeemReward:id=>dispatch({type:"redeemReward",id}),
  };
  return <Context.Provider value={value}>{children}</Context.Provider>;
}
export function useMockApp() { const value=useContext(Context); if(!value)throw new Error("MockAppProvider is missing"); return value; }
