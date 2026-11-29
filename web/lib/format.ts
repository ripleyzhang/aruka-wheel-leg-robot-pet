import { format, parseISO } from "date-fns";
export const shortDate = (date: string) => format(parseISO(date), "MMM d");
export const dateTime = (date: string) => format(parseISO(date), "MMM d, h:mm a");
export const localInput = (date: string | null) => date ? format(parseISO(date), "yyyy-MM-dd'T'HH:mm") : "";
