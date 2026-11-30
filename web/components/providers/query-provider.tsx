"use client";
import { useState } from "react";
import { QueryClient, QueryClientProvider } from "@tanstack/react-query";
export function QueryProvider({children}:{children:React.ReactNode}) {
  const [client]=useState(()=>new QueryClient({defaultOptions:{queries:{refetchOnWindowFocus:true,refetchOnReconnect:true,retry:1}}}));
  return <QueryClientProvider client={client}>{children}</QueryClientProvider>;
}
