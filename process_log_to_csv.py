import re
import csv

# Input and output filenames
input_file = "nrf9160DK Tim (VCOM0)_sync_1_hour.log"
output_file = "ntp_sync_data.csv"

# Regular expressions for each value
patterns = {
    "t": re.compile(r"t=(\d+\.\d+)s"),
    "raw": re.compile(r"raw=([-\d.]+)\s*ms"),
    "MA": re.compile(r"MA=([-\d.]+)\s*ms"),
    "LS": re.compile(r"LS=([-\d.]+)\s*ms"),
    "LS_drift": re.compile(r"LS=[-\d.]+\s*ms\s*\(drift=([-\d.]+)\s*ms/s\)"),
    "KF": re.compile(r"KF=([-\d.]+)\s*ms"),
    "KF_drift": re.compile(r"KF=[-\d.]+\s*ms\s*\(KF drift=([-\d.]+)\)"),
    "RTT": re.compile(r"RTT:\s*([-\d.]+)\s*ms"),
    "Offset": re.compile(r"Offset:\s*([-\d.]+)\s*ms"),
    "SS_CR": re.compile(r"SS_CR:\s*([-\d.]+)\s*ms"),
    "Sys before": re.compile(r"Sys before:\s*(\d+)"),
    "Sys after": re.compile(r"Sys after:\s*(\d+)"),
    "NTP": re.compile(r"NTP:\s*(\d+)"),
    "Expected time": re.compile(r"Expected set time:\s*(\d+)"),
    "Diff sys": re.compile(r"diff with sys time:\s*([-\d.]+)")
}

# Column order for the CSV
columns = list(patterns.keys())

rows = []
current_entry = {}

with open(input_file, "r", encoding="utf-8") as f:
    for line in f:
        line = line.strip()

        # Match each pattern
        for key, pattern in patterns.items():
            match = pattern.search(line)
            if match:
                val = match.group(1)
                # Replace dot with comma for decimals
                if "." in val:
                    val = val.replace(".", ",")
                current_entry[key] = val

        # Save entry when we reach success marker
        if "NTP sync successful!" in line and current_entry:
            rows.append(current_entry)
            current_entry = {}

# Write CSV
with open(output_file, "w", newline="", encoding="utf-8") as csvfile:
    writer = csv.DictWriter(csvfile, fieldnames=columns, delimiter=';')
    writer.writeheader()
    for row in rows:
        writer.writerow(row)

print(f"✅ Processed {len(rows)} successful NTP syncs and saved to {output_file}")

# --- Plot NTP sync metrics over time ---
import datetime as dt
import matplotlib.pyplot as plt
import matplotlib.dates as mdates

system_time = []
raw_vals = []
ma_vals = []
ls_vals = []
kf_vals = []
diff_sys_vals = []

for row in rows:
    try:
        # Parse time from Sys after (ms since epoch)
        t_ms = float(row.get("Sys after", 0))
        t = dt.datetime.utcfromtimestamp(t_ms / 1000.0)
        system_time.append(t)

        # Convert numbers with commas back to float
        def parse_num(value):
            if value is None or value == "":
                return None
            return float(value.replace(",", "."))

        raw_vals.append(parse_num(row.get("raw", "0")))
        ma_vals.append(parse_num(row.get("MA", "0")))
        ls_vals.append(parse_num(row.get("LS", "0")))
        kf_vals.append(parse_num(row.get("KF", "0")))
        diff_sys_vals.append(parse_num(row.get("Diff sys", "0")))

    except (ValueError, TypeError):
        continue

if system_time:
    plt.figure(figsize=(10, 6))
    plt.plot(system_time, raw_vals, label="Raw (ms)")
    plt.plot(system_time, ma_vals, label="MA (ms)")
    plt.plot(system_time, ls_vals, label="LS (ms)")
    plt.plot(system_time, kf_vals, label="KF (ms)")
    plt.plot(system_time, diff_sys_vals, label="Diff with Sys Time (ms)")

    plt.xlabel("System time after NTP sync (UTC)")
    plt.ylabel("Milliseconds [ms]")
    plt.title("NTP Sync Timing and Offset Metrics")
    plt.legend()
    plt.grid(True)

    # Format x-axis as HH:MM:SS:ms
    ax = plt.gca()
    ax.xaxis.set_major_formatter(mdates.DateFormatter("%H:%M:%S"))
    plt.gcf().autofmt_xdate()
    plt.tight_layout()
    plt.show()
else:
    print("⚠️ No valid data found for plotting.")
