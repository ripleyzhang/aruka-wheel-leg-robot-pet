import "server-only";
import { getDatabase } from "@/lib/supabase/server";
import { dbError, AppError } from "@/lib/api/responses";
export async function pointsBalance():Promise<number> {
  const {data,error}=await getDatabase().rpc("get_points_balance");
  if(error)dbError(error);
  if(data===null||data===undefined) throw new AppError("DATABASE_ERROR","Points balance unavailable.",500);
  const value=Number(data);
  if(!Number.isSafeInteger(value)) throw new AppError("DATABASE_ERROR","Points balance unavailable.",500);
  return value;
}
