"use client";
import { easternReminderInput } from "@/lib/reminder-time";
import { useState } from "react";
import { format } from "date-fns";
import { DndContext,PointerSensor,KeyboardSensor,useSensor,useSensors,useDroppable,type DragEndEvent } from "@dnd-kit/core";
import { SortableContext,useSortable,sortableKeyboardCoordinates,verticalListSortingStrategy } from "@dnd-kit/sortable";
import { CSS } from "@dnd-kit/utilities";
import { BookOpen,BriefcaseBusiness,House,CalendarDays,Clock3,GripVertical,Play,Check,Plus,Pencil,Trash2,ArrowUp,ArrowDown } from "lucide-react";
import { Button } from "@/components/ui/button";
import { shortDate } from "@/lib/format";
import { useTasks,useTaskActions } from "@/hooks/use-tasks";
import { usePointsBalance } from "@/hooks/use-points-balance";
import type { Task,TaskCategory } from "@/types/domain";
import { LiveTaskDialog } from "./task-dialog-live";
import { RewardQuadrant } from "@/components/rewards/reward-quadrant";

type Sort="manual"|"due_date"|"scheduled_date"|"reward_points";
type Filter="pending"|"completed"|"all";
const categories=[{id:"coursework",title:"Coursework",Icon:BookOpen,color:"var(--coursework)"},{id:"daily_life",title:"Daily Life",Icon:House,color:"var(--daily-life)"},{id:"work",title:"Work",Icon:BriefcaseBusiness,color:"var(--work)"}] as const;
function compareManualOrder(a: Task, b: Task) {
  return a.sort_order - b.sort_order || a.id.localeCompare(b.id);
}

function compareByField(a: Task, b: Task, sort: Exclude<Sort, "manual">) {
  const difference = sort === "reward_points"
    ? b.reward_points - a.reward_points
    : (a[sort] ?? "9999").localeCompare(b[sort] ?? "9999");
  return difference || a.sort_order - b.sort_order;
}
function TaskCard({task,siblings,manual,busy,onEdit,onMove,onAction}:{task:Task;siblings:Task[];manual:boolean;busy:boolean;onEdit:(task:Task)=>void;onMove:(id:string,category:TaskCategory,before?:string)=>void;onAction:(action:"start"|"complete"|"delete",id:string)=>void}){
  const {attributes,listeners,setNodeRef,transform,transition,isDragging}=useSortable({id:task.id,disabled:!manual||busy});
  const position = siblings.findIndex(item => item.id === task.id);
  const overdue=task.status!=="completed"&&!!task.due_date&&task.due_date<format(new Date(),"yyyy-MM-dd");
  return <article ref={setNodeRef} style={{transform:CSS.Transform.toString(transform),transition,opacity:isDragging?.5:1}} className="min-w-0 rounded-xl border bg-[#fcfbfa] p-3.5">
    <div className="flex items-start gap-2.5"><input aria-label={`Complete ${task.title}`} type="checkbox" checked={task.status==="completed"} disabled={busy||task.status==="completed"} onChange={()=>onAction("complete",task.id)} className="mt-1 size-4 accent-[#89aa97]"/>
      <div className="min-w-0 flex-1"><p className={`break-words text-sm font-medium ${task.status==="completed"?"text-muted-foreground line-through":""}`}>{task.title}</p><div className="mt-2 flex flex-wrap gap-x-3 gap-y-1 text-xs text-muted-foreground">
        {task.due_date&&<span className={overdue?"text-[#a46548]":""}>Due {shortDate(task.due_date)}{overdue&&" · overdue"}</span>}
        {task.scheduled_date&&<span><CalendarDays size={12} className="mr-1 inline"/>Scheduled {shortDate(task.scheduled_date)}</span>}
        {task.reminder_time&&<span><Clock3 size={12} className="mr-1 inline"/>Reminder {easternReminderInput(task.reminder_time).replace("T"," ")} ET</span>}
        <span className="font-medium">+{task.reward_points} pts</span>{task.status==="in_progress"&&<span className="text-[#725878]">In progress</span>}
      </div></div>{manual&&<button type="button" aria-label={`Drag ${task.title}`} className="cursor-grab touch-none rounded p-1 text-muted-foreground" {...attributes} {...listeners}><GripVertical size={16}/></button>}</div>
    <div className="mt-3 flex flex-wrap items-center gap-1 pl-6">
      {task.status==="pending"&&<Button size="xs" variant="outline" disabled={busy} onClick={()=>onAction("start",task.id)}><Play/>Start</Button>}
      {task.status!=="completed"&&<Button size="xs" variant="outline" disabled={busy} onClick={()=>onAction("complete",task.id)}><Check/>Complete</Button>}
      <Button size="icon-xs" variant="ghost" aria-label={`Edit ${task.title}`} disabled={busy} onClick={()=>onEdit(task)}><Pencil/></Button>
      <Button size="icon-xs" variant="ghost" aria-label={`Delete ${task.title}`} disabled={busy} onClick={()=>{if(window.confirm(`Delete ${task.title}?`))onAction("delete",task.id);}}><Trash2/></Button>
      {manual&&<><Button size="icon-xs" variant="ghost" aria-label={`Move ${task.title} up`} disabled={busy||position<=0} onClick={()=>onMove(task.id,task.category,siblings[position-1].id)}><ArrowUp/></Button><Button size="icon-xs" variant="ghost" aria-label={`Move ${task.title} down`} disabled={busy||position>=siblings.length-1} onClick={()=>onMove(task.id,task.category,siblings[position+2]?.id)}><ArrowDown/></Button></>}
      <label className="ml-auto text-xs text-muted-foreground">Move to <select aria-label={`Move ${task.title} to category`} className="rounded border bg-white px-1 py-0.5" disabled={busy} value={task.category} onChange={e=>onMove(task.id,e.target.value as TaskCategory)}>{categories.map(c=><option key={c.id} value={c.id}>{c.title}</option>)}</select></label>
    </div>
  </article>;
}
function Quadrant({category,tasks,sort,filter,busy,onAdd,onEdit,onMove,onAction}:{category:typeof categories[number];tasks:Task[];sort:Sort;filter:Filter;busy:boolean;onAdd:(c:TaskCategory)=>void;onEdit:(t:Task)=>void;onMove:(id:string,c:TaskCategory,before?:string)=>void;onAction:(a:"start"|"complete"|"delete",id:string)=>void}){
  const {setNodeRef,isOver}=useDroppable({id:`category:${category.id}`,disabled:sort!=="manual"||busy});
  const all = tasks.filter(task => task.category === category.id);
  if (sort === "manual") all.sort(compareManualOrder);
  const visible = all.filter(task => filter === "all" ||
    (filter === "pending" ? task.status !== "completed" : task.status === "completed"));
  if (sort !== "manual") visible.sort((a, b) => compareByField(a, b, sort));
  return <section ref={setNodeRef} className={`panel ${isOver?"ring-2 ring-[#b59abb]":""}`} style={{borderTop:`3px solid ${category.color}`}}><div className="mb-5 flex items-start justify-between gap-3"><div><div className="flex items-center gap-2"><category.Icon size={19} style={{color:category.color}}/><h2 className="text-lg font-semibold">{category.title}</h2></div><p className="quiet mt-1">{all.length} {all.length===1?"task":"tasks"}</p></div><Button size="sm" variant="outline" onClick={()=>onAdd(category.id)}><Plus/>Add task</Button></div>
    <SortableContext items={visible.map(t=>t.id)} strategy={verticalListSortingStrategy}><div className="space-y-3">{visible.length?visible.map(t=><TaskCard key={t.id} task={t} siblings={all} manual={sort==="manual"} busy={busy} onEdit={onEdit} onMove={onMove} onAction={onAction}/>):<p className="quiet rounded-xl border border-dashed p-6 text-center">No tasks here yet.</p>}</div></SortableContext>
  </section>;
}
export function TaskBoardLive(){
  const query=useTasks(),balance=usePointsBalance(),actions=useTaskActions();
  const tasks=query.data??[];const [sort,setSort]=useState<Sort>("manual"),[filter,setFilter]=useState<Filter>("pending");
  const [dialog,setDialog]=useState(false),[category,setCategory]=useState<TaskCategory>("coursework"),[editing,setEditing]=useState<Task>();
  const [error,setError]=useState(""),[notice,setNotice]=useState("");
  const busy=actions.remove.isPending||actions.start.isPending||actions.complete.isPending||actions.move.isPending;
  const sensors=useSensors(useSensor(PointerSensor,{activationConstraint:{distance:5}}),useSensor(KeyboardSensor,{coordinateGetter:sortableKeyboardCoordinates}));
  const categoryOrder = (category: TaskCategory) =>
    tasks.filter(task => task.category === category).sort(compareManualOrder).map(task => task.id);
  const onMove=async(id:string,target:TaskCategory,before?:string)=>{
    const task=tasks.find(t=>t.id===id);if(!task||busy)return;
    const source = categoryOrder(task.category);
    const dest = target === task.category ? source : categoryOrder(target);
    try{setError("");setNotice("");await actions.move.mutateAsync({task_id:id,target_category:target,before_id:before??null,expected_source_ids:source,expected_target_ids:dest});setNotice("Task order saved.");}
    catch(e){setError(e instanceof Error?e.message:"Move failed.");}
  };
  const onAction=async(action:"start"|"complete"|"delete",id:string)=>{
    try{setError("");setNotice("");if(action==="start")await actions.start.mutateAsync(id);else if(action==="complete")await actions.complete.mutateAsync(id);else await actions.remove.mutateAsync(id);setNotice(action==="complete"?"Task completed; points updated.":action==="start"?"Task started.":"Task deleted.");}
    catch(e){setError(e instanceof Error?e.message:"Task update failed.");}
  };
  const onDragEnd=({active,over}:DragEndEvent)=>{if(!over||active.id===over.id)return;const target=tasks.find(t=>t.id===over.id);if(target)void onMove(String(active.id),target.category,target.id);else if(String(over.id).startsWith("category:"))void onMove(String(active.id),String(over.id).slice(9) as TaskCategory);};
  const add=(c:TaskCategory)=>{setCategory(c);setEditing(undefined);setDialog(true);};
  return <><div className="mb-7 flex flex-wrap items-end justify-between gap-4"><div><p className="mb-2 text-xs font-semibold uppercase tracking-[.2em] text-[#967a9b]">Task Board · Database-connected</p><h1 className="text-3xl font-semibold tracking-tight">Task Board</h1><p className="quiet mt-2">{format(new Date(),"EEEE, MMMM d, yyyy")} · {query.isLoading?"Loading tasks…":`${tasks.filter(t=>t.status!=="completed").length} pending tasks`}</p></div><div className="flex items-center gap-3"><span className="rounded-xl border bg-white px-4 py-2 text-sm"><strong>{balance.isPending?"Loading…":balance.isError?"Unavailable":balance.data?.balance}</strong> points available</span><Button onClick={()=>add("coursework")}><Plus/>Add task</Button></div></div>
    {query.isError&&<div role="alert" className="panel mb-5 text-red-700">Tasks unavailable. {query.error.message} <Button variant="outline" size="sm" onClick={()=>void query.refetch()}>Retry</Button></div>}
    {balance.isError&&<p role="alert" className="mb-5 text-sm text-red-700">Points balance unavailable. <Button size="xs" variant="outline" onClick={()=>void balance.refetch()}>Retry</Button></p>}
    {error&&<p role="alert" className="mb-5 text-sm text-red-700">{error}</p>}
    {notice&&<p role="status" className="mb-5 text-sm text-[#567661]">{notice}</p>}
    {query.isPending?<p className="quiet py-12">Loading task board…</p>:query.isError?null:<><div className="mb-5 flex flex-wrap gap-4"><label className="field w-auto!">Show<select className="field-control" value={filter} onChange={e=>setFilter(e.target.value as Filter)}><option value="pending">Pending</option><option value="completed">Completed</option><option value="all">All</option></select></label><label className="field w-auto!">Sort by<select className="field-control" value={sort} onChange={e=>setSort(e.target.value as Sort)}><option value="manual">Manual order</option><option value="due_date">Due date</option><option value="scheduled_date">Scheduled date</option><option value="reward_points">Reward points</option></select></label></div>
      <DndContext sensors={sensors} onDragEnd={onDragEnd}><div className="grid items-start gap-5 md:grid-cols-2">{categories.map(c=><Quadrant key={c.id} category={c} tasks={tasks} sort={sort} filter={filter} busy={busy} onAdd={add} onEdit={t=>{setEditing(t);setCategory(t.category);setDialog(true);}} onMove={onMove} onAction={onAction}/>)}<RewardQuadrant/></div></DndContext></>}
    {dialog&&<LiveTaskDialog open={dialog} onOpenChange={setDialog} onSaved={()=>setNotice("Task saved.")} task={editing} category={category}/>}
  </>;
}
