"""Read GALANTIS_SEARCH_FRAME_TRACE=1 WAYLAND_DEBUG=client stderr, emit timing CSV.

Do not save the unfiltered protocol (it may contain input). Pass stage
boundaries as GG_STAGE <name> lines. A callback without a buffer has no
presentation sample. Only count gaps within a continuous animation.
"""
import csv
import re
import sys


def trace(lines, output):
    writer = csv.writer(output, lineterminator="\n")
    writer.writerow("stage tick_ns refresh_ns rendered presented discarded card_w card_h pill_x pill_y pill_w pill_h "
                    "surface status presentation_ns period_ns sequence delta_ns skipped".split())
    stage = "open"
    epoch = 0
    pending = {}
    previous = {}
    tick = [""] * 11
    for line in lines:
        if line.startswith("GG_STAGE "):
            stage = line.split()[1]
            epoch += 1
        elif line.startswith("GG_FRAME "):
            tick = line.split()[1:]
        request = re.search(r'\.feedback\(wl_surface#(\d+), new id wp_presentation_feedback#(\d+)', line)
        if request:
            surface, feedback = request.groups()
            pending[feedback] = (stage, tick, surface, epoch)
        event = re.search(r'wp_presentation_feedback#(\d+)\.(presented|discarded)\((.*?)\)', line)
        if not event or event[1] not in pending:
            continue
        name, frame, surface, batch = pending.pop(event[1])
        row = [name, *frame, surface, event[2]]
        if event[2] == "discarded":
            writer.writerow(row + [""] * 5)
            continue
        hi, lo, ns, refresh, shi, slo, flags = map(int, event[3].split(","))
        stamp = ((hi << 32) + lo) * 10**9 + ns
        seq = (shi << 32) + slo
        dt = missed = ""
        key = batch, surface
        if key in previous:
            t, s = previous[key]
            dt = stamp - t
            if seq and s:
                missed = max(0, seq - s - 1)
            elif refresh:
                missed = max(0, round(dt / refresh) - 1)
        previous[key] = stamp, seq
        writer.writerow(row + [stamp, refresh, seq, dt, missed])
    for name, frame, surface, batch in pending.values():
        writer.writerow([name, *frame, surface, "unresolved"] + [""] * 5)


if __name__ == "__main__":
    trace(sys.stdin, sys.stdout)
