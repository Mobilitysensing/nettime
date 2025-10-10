import re
import csv

# Input and output filenames
input_file = "nrf9160DK Tim (VCOM0).log"
output_file = "ntp_data.csv"

# Regular expressions to match lines of interest
patterns = {
    "t": re.compile(r"Update Trigger:\s*(.*)"),
    "System time before NTP req": re.compile(r"System time before NTP req:\s*(\d+)"),
    "System time after NTP req": re.compile(r"System time after NTP req:\s*(\d+)"),
    "Duration NTP lookup": re.compile(r"Duration NTP lookup:\s*([\d.]+)"),
    "NTP Time": re.compile(r"NTP Time:\s*(\d+)"),
    "RTT": re.compile(r"RTT:\s*([\d.]+)"),
    "Offset": re.compile(r"Offset:\s*([\d.]+)"),
    "Expected system time": re.compile(r"Expected system time:\s*(\d+)"),
    "Diff (Sys-NTP)": re.compile(r"Diff \(Sys-NTP\):\s*([-\d.]+)"),
    "Diff (Sys-Expected)": re.compile(r"Diff \(Sys-Expected\):\s*([-\d.]+)"),
    "T4 time": re.compile(r"T4 time:\s*([\d.]+)"),
    "Time till T4 was set": re.compile(r"Time till T4 was set:\s*([-\d.]+)"),
}

# Columns for CSV
columns = list(patterns.keys())

rows = []
current_entry = {}

with open(input_file, "r", encoding="utf-8") as f:
    for line in f:
        line = line.strip()

        # # Replace all "." with "," for decimal consistency
        # line = line.replace(".", ",")
        for key, pattern in patterns.items():
            match = pattern.search(line)
            if match:
                current_entry[key] = match.group(1)
                # When we find a new "Update Trigger", start a new entry
                if key == "t" and len(current_entry) > 1:
                    rows.append(current_entry)
                    current_entry = {"t": match.group(1)}

# Append the last entry if not empty
if current_entry:
    rows.append(current_entry)

# Write to CSV
with open(output_file, "w", newline="", encoding="utf-8") as csvfile:
    writer = csv.DictWriter(csvfile, fieldnames=columns, delimiter=';')
    writer.writeheader()
    for row in rows:
        writer.writerow(row)

print(f"✅ Processed {len(rows)} entries and saved to {output_file}")
