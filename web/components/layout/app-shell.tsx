"use client";
import Link from "next/link";
import { usePathname } from "next/navigation";
import { Bot, ClipboardList, Radio } from "lucide-react";
import { Toaster } from "@/components/ui/sonner";

export function AppShell({ children }: { children: React.ReactNode }) {
  const path = usePathname();
  const links = [{ href: "/", title: "Task Board", Icon: ClipboardList }, { href: "/robot", title: "Robot Monitor", Icon: Radio }];
  return <div className="min-h-screen">
    <header className="border-b bg-white/90"><div className="mx-auto flex max-w-7xl flex-wrap items-center gap-4 px-4 py-4 sm:px-8">
      <Link href="/" className="flex items-center gap-2 text-lg font-semibold tracking-tight"><span className="grid size-9 place-items-center rounded-xl bg-[#f0ebf2] text-[#806787]"><Bot size={21}/></span>Aruka</Link>
      <nav aria-label="Main navigation" className="order-3 flex w-full gap-1 sm:order-none sm:ml-8 sm:w-auto">
        {links.map(({ href, title, Icon }) => <Link key={href} href={href} aria-current={path === href ? "page" : undefined} className={`inline-flex items-center gap-2 rounded-lg px-3 py-2 text-sm font-medium ${path === href ? "bg-[#f0ebf2] text-[#725878]" : "text-muted-foreground hover:bg-muted"}`}><Icon size={16}/>{title}</Link>)}
      </nav>
      <div className="ml-auto flex flex-wrap items-center gap-2 text-xs text-muted-foreground"><span className="rounded-full border px-2 py-1 font-medium">Public Classroom Demo</span><span className="hidden items-center gap-1 sm:inline-flex"><span className="size-2 rounded-full bg-sky-500"/>Robot Monitor: Database-backed</span></div>
    </div></header>
    <main className="mx-auto max-w-7xl px-4 py-8 sm:px-8 sm:py-10">{children}</main><Toaster richColors position="top-right" />
  </div>;
}
