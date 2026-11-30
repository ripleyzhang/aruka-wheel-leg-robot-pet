import { z } from "zod";
export const rewardId=z.uuid();
export const emptyQuerySchema=z.strictObject({});
export const emptyBodySchema=z.strictObject({});
export const createRewardSchema=z.strictObject({title:z.string().trim().min(1).max(200),points_cost:z.number().int().min(1).max(2147483647)});
export const updateRewardSchema=createRewardSchema;
export const transactionQuerySchema=z.strictObject({limit:z.coerce.number().int().min(1).max(100).default(25),offset:z.coerce.number().int().min(0).max(10000).default(0)});
export type RewardInput=z.infer<typeof createRewardSchema>;
