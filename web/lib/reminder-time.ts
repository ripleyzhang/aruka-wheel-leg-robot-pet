const eastern = new Intl.DateTimeFormat("sv-SE", {
  timeZone: "America/New_York", year: "numeric", month: "2-digit",
  day: "2-digit", hour: "2-digit", minute: "2-digit", hourCycle: "h23",
});

export function easternReminderInput(instant: string): string {
  return eastern.format(new Date(instant)).replace(" ", "T");
}

export function easternReminderChoices(wall: string): string[] {
  if (!/^\d{4}-\d{2}-\d{2}T\d{2}:(00|30)$/.test(wall)) return [];
  return ["-04:00", "-05:00"].flatMap(offset => {
    const instant = new Date(wall + offset);
    if (!Number.isFinite(instant.getTime())) return [];
    const utc = instant.toISOString();
    return easternReminderInput(utc) === wall ? [utc] : [];
  });
}
