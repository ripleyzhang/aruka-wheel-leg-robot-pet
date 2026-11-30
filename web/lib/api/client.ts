export async function api<T>(path:string,method="GET",input?:unknown):Promise<T> {
  let response:Response;
  try {response=await fetch(path,{method,headers:input===undefined?undefined:{"Content-Type":"application/json"},body:input===undefined?undefined:JSON.stringify(input),cache:"no-store"});}
  catch {throw new Error("Network unavailable. Try again.");}
  const payload=await response.json() as {success:boolean;data?:T;error?:{message:string;code:string}};
  if(!response.ok||!payload.success) throw new Error(payload.error?.message??"Request failed. Try again.");
  return payload.data as T;
}
