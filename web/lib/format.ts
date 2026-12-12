import { format, parseISO } from "date-fns";
export const shortDate = (date: string) => format(parseISO(date), "MMM d");
