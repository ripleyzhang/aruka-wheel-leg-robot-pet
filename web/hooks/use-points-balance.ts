"use client";
import { useQuery } from "@tanstack/react-query";
import { api } from "@/lib/api/client";
export function usePointsBalance(){return useQuery({queryKey:["points","balance"],queryFn:()=>api<{balance:number}>("/api/points/balance"),refetchInterval:()=>typeof document!=="undefined"&&document.visibilityState==="visible"?15000:false});}
