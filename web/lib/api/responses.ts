import { ZodError } from "zod";

export class AppError extends Error {
  constructor(public code:string, message:string, public status:number) { super(message); }
}
export function dbError(error:{code?:string;message?:string}):never {
  if(error.message?.includes("Insufficient points")) throw new AppError("INSUFFICIENT_POINTS","There are not enough points to redeem this reward.",409);
  if(error.message?.includes("Redeemed reward is immutable") || error.message?.includes("Redeemed reward cost cannot change")) throw new AppError("CONFLICT","A redeemed reward's cost cannot be changed.",409);
  if(error.message?.includes("Redeem rewards using redeem_reward")) throw new AppError("CONFLICT","Use the redemption action to change this reward's status.",409);
  if(error.code==="P0002" || error.message==="Task unavailable for completion") throw new AppError("NOT_FOUND","The requested record was not found.",404);
  if(error.code==="40001") throw new AppError("ORDER_CONFLICT","Task order changed. Refresh and retry.",409);
  if(["23505","23514","22023","P0001"].includes(error.code??"")) throw new AppError("CONFLICT","This operation is not available for the current record.",409);
  if(error.message?.includes("fetch failed")) throw new AppError("DATABASE_UNAVAILABLE","Database connection unavailable. Try again.",503);
  throw new AppError("DATABASE_ERROR","The request could not be completed. Try again.",500);
}
export function ok(data:unknown,status=200) {return Response.json({success:true,data},{status,headers:{"Cache-Control":"no-store"}});}
export function fail(error:unknown) {
  if(error instanceof ZodError) return Response.json({success:false,error:{code:"VALIDATION_ERROR",message:error.issues[0]?.message??"Invalid request."}},{status:400});
  const e=error instanceof AppError ? error : new AppError("INTERNAL_ERROR","Something went wrong. Try again.",500);
  return Response.json({success:false,error:{code:e.code,message:e.message}},{status:e.status});
}
export async function body(request:Request,maxBytes=8192) {
  if(Number(request.headers.get("content-length")??0)>maxBytes) throw new AppError("VALIDATION_ERROR","Request too large.",400);
  const reader=request.body?.getReader();
  if(!reader) throw new AppError("VALIDATION_ERROR","JSON body required.",400);
  const chunks:Uint8Array[]=[];let size=0;
  while(true){
    const {value,done}=await reader.read();if(done)break;
    size+=value.byteLength;
    if(size>maxBytes){await reader.cancel();throw new AppError("VALIDATION_ERROR","Request too large.",400);}
    chunks.push(value);
  }
  const bytes=new Uint8Array(size);let offset=0;
  for(const chunk of chunks){bytes.set(chunk,offset);offset+=chunk.byteLength;}
  let text:string;
  try{text=new TextDecoder("utf-8",{fatal:true}).decode(bytes);}catch{throw new AppError("VALIDATION_ERROR","Invalid text encoding.",400);}
  try {return JSON.parse(text) as unknown;} catch {throw new AppError("VALIDATION_ERROR","Invalid JSON body.",400);}
}
