import re
import csv
import matplotlib.pyplot as plt

# Input and output filenames
input_file = "nrf9160DK Tim (VCOM0).log"
output_file = "ntp_data.csv"

# Regular expressions to match lines of interest
patterns = {
    "t": re.compile(r"Update Trigger:\s*(.*)"),
    "T1 (send)": re.compile(r"T1 \(send\):\s*([-\d.]+)"),
    "T2 (recv server)": re.compile(r"T2 \(recv server\):\s*([-\d.]+)"),
    "T3 (send server)": re.compile(r"T3 \(send server\):\s*([-\d.]+)"),
    "T4 (recv)": re.compile(r"T4 \(recv\):\s*([-\d.]+)"),
    "T4 - T1 (client recv - client send)": re.compile(r"T4 - T1 \(client recv - client send\):\s*([-\d.]+)"),
    "T2 - T1 (server recv - client send)": re.compile(r"T2 - T1 \(server recv - client send\):\s*([-\d.]+)"),
    "T3 - T2 (server send - server recv)": re.compile(r"T3 - T2 \(server send - server recv\):\s*([-\d.]+)"),
    "T4 - T3 (client recv - server send)": re.compile(r"T4 - T3 \(client recv - server send\):\s*([-\d.]+)"),
    "System time before NTP req": re.compile(r"System time before NTP req:\s*([-\d]+)"),
    "System time after NTP req": re.compile(r"System time after NTP req:\s*([-\d]+)"),
    "Duration NTP lookup": re.compile(r"Duration NTP lookup:\s*([-\d.]+)"),
    "NTP Time": re.compile(r"NTP Time:\s*([-\d]+)"),
    "RTT": re.compile(r"RTT:\s*([-\d.]+)"),
    "Offset": re.compile(r"Offset:\s*([-\d.]+)"),
    "SS_CR": re.compile(r"SS_CR:\s*([-\d.]+)"),
    "From T4 to sys time": re.compile(r"From T4 to sys time:\s*([-\d.]+)"),
    "Expected NTP time": re.compile(r"Expected NTP time:\s*([-\d]+)"),
    "Diff (Sys-NTP)": re.compile(r"Diff \(Sys-NTP\):\s*([-\d.]+)"),
    "Diff (Sys-Expected)": re.compile(r"Diff \(Sys-Expected\):\s*([-\d.]+)"),
    "Diff (Expected-NTP)": re.compile(r"Diff \(Expected-NTP\):\s*([-\d.]+)"),
    "redos": re.compile(r"redos:\s*([-\d]+)"),
}

columns = list(patterns.keys())

rows = []
current_entry = {}

# --- Parse the log file ---
with open(input_file, "r", encoding="utf-8") as f:
    for line in f:
        line = line.strip()
        for key, pattern in patterns.items():
            match = pattern.search(line)
            if match:
                current_entry[key] = match.group(1)
                # When we find a new Update Trigger, finalize the previous block
                if key == "t" and len(current_entry) > 1:
                    # Only save if NTP succeeded
                    if "NTP Time" in current_entry:
                        rows.append(current_entry)
                    current_entry = {"t": match.group(1)}

# Add the final block if valid
if current_entry and "NTP Time" in current_entry:
    rows.append(current_entry)

# --- Write CSV (replace . with , for Excel) ---
with open(output_file, "w", newline="", encoding="utf-8") as csvfile:
    writer = csv.DictWriter(csvfile, fieldnames=columns, delimiter=';')
    writer.writeheader()
    for row in rows:
        for k, v in row.items():
            if re.match(r"^-?\d+(\.\d+)?$", v):
                row[k] = v.replace('.', ',')
        writer.writerow(row)

print(f"✅ Processed {len(rows)} valid NTP entries and saved to {output_file}")

# --- Plot the three Diff values ---
import datetime as dt
import time
import matplotlib.dates as mdates
import matplotlib.pyplot as plt

# --- Plot the three Diff values ---
system_time = []
diff_sys_ntp = []
diff_sys_expected = []
diff_expected_ntp = []

for row in rows:
    try:
        # Convert from ms since epoch to datetime
        t_ms = float(row.get("System time after NTP req", 0))
        # Now convert t_ms to a time object
        t = dt.datetime.utcfromtimestamp(t_ms / 1000.0)
        system_time.append(t)
        diff_sys_ntp.append(float(row.get("Diff (Sys-NTP)", 0)))
        diff_sys_expected.append(float(row.get("Diff (Sys-Expected)", 0)))
        diff_expected_ntp.append(float(row.get("Diff (Expected-NTP)", 0)))
    except (ValueError, TypeError):
        continue

if system_time:
    plt.figure(figsize=(10, 6))
    plt.plot(system_time, diff_sys_ntp, label="Diff (Sys-NTP)")
    plt.plot(system_time, diff_sys_expected, label="Diff (Sys-Expected)")
    plt.plot(system_time, diff_expected_ntp, label="Diff (Expected-NTP)")
    plt.xlabel("System time after NTP req (UTC)")
    plt.ylabel("Difference [ms]")
    plt.title("NTP Time Differences (Valid Lookups Only)")
    plt.legend()
    plt.grid(True)
    
    # Format x-axis as HH:MM:SS:ms
    ax = plt.gca()
    ax.xaxis.set_major_formatter(
        mdates.DateFormatter("%H:%M:%S")  # shows hours, minutes, seconds, milliseconds
    )
    plt.gcf().autofmt_xdate()  # rotate labels for readability
    
    plt.tight_layout()
    plt.show()
else:
    print("⚠️ No valid data found for plotting.")
