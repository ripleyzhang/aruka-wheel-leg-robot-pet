const reminderIntervalMinutes = 10;
export const reminderMinutes = Array.from({ length: 60 / reminderIntervalMinutes }, (_, index) =>
  String(index * reminderIntervalMinutes).padStart(2, "0"));

export const reminderTimeError = "Choose a valid Eastern time in 10-minute increments.";

const eastern = new Intl.DateTimeFormat("sv-SE", {
  timeZone: "America/New_York", year: "numeric", month: "2-digit",
  day: "2-digit", hour: "2-digit", minute: "2-digit", hourCycle: "h23",
});

export function easternReminderInput(instant: string): string {
  return eastern.format(new Date(instant)).replace(" ", "T");
}

export function isTenMinuteReminderTime(instant: string): boolean {
  return Date.parse(instant) % (reminderIntervalMinutes * 60_000) === 0 &&
    !/\.\d*[1-9]/.test(instant);
}

export function easternReminderChoices(wall: string): string[] {
  if (!/^\d{4}-\d{2}-\d{2}T\d{2}:\d{2}$/.test(wall) || !reminderMinutes.includes(wall.slice(-2))) return [];
  return ["-04:00", "-05:00"].flatMap(offset => {
    const instant = new Date(wall + offset);
    if (!Number.isFinite(instant.getTime())) return [];
    const utc = instant.toISOString();
    return easternReminderInput(utc) === wall ? [utc] : [];
  });
}
