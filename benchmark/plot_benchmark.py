#!/usr/bin/env python3
"""
Generate doc/benchmark_chart.png directly from Google Benchmark JSON outputs.

Usage:
    python3 benchmark/plot_benchmark.py \
        --json /tmp/jgc_bench_json.json \
        --msgpack /tmp/jgc_bench_msgpack.json \
        --cbor /tmp/jgc_bench_cbor.json \
        --out doc/benchmark_chart.png
"""

import argparse
import json
import sys
from pathlib import Path

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
from matplotlib.patches import FancyBboxPatch
import numpy as np

# GitHub Dark theme matching doc/json-gen-c.png
BG         = "#0D1117"
CARD_BG    = "#161B22"
PLOT_BG    = "#161B22"
BORDER     = "#30363D"
GRID_COL   = "#262C36"
TEXT_MAIN  = "#F0F6FC"
TEXT_SUB   = "#8B949E"
TEXT_VAL   = "#C9D1D9"
ROW_HL     = "#13233A"
ROW_HL_EC  = "#1F6FEB"

# High-contrast, colorblind-safe accents
C_BLUE     = "#58A6FF"
C_GREEN    = "#3FB950"
C_ORANGE   = "#F0883E"
C_CYAN     = "#39C5CF"
C_PURPLE   = "#BC8CFF"


def load_bench_map(path: Path) -> tuple[dict, dict]:
    """Load Google Benchmark JSON -> (context, {base_name: entry})."""
    with path.open("r", encoding="utf-8") as f:
        data = json.load(f)

    entries = {}
    # Prefer _median aggregates; fall back to single-run entries
    for row in data.get("benchmarks", []):
        name = row.get("name", "")
        agg = row.get("aggregate_name")
        if agg == "median":
            base = name[:-len("_median")] if name.endswith("_median") else name
            entries[base] = row
        elif agg is None and name not in entries:
            entries[name] = row
    return data.get("context", {}), entries


def ns_of(entries: dict, key: str) -> float:
    row = entries.get(key)
    if row is None:
        raise KeyError(f"Missing benchmark key: {key}")
    val = float(row["real_time"])
    unit = row.get("time_unit", "ns")
    if unit == "us":
        return val * 1e3
    if unit == "ms":
        return val * 1e6
    if unit == "s":
        return val * 1e9
    return val


def mib_s_of(entries: dict, key: str) -> float:
    row = entries.get(key, {})
    bps = float(row.get("bytes_per_second", 0.0))
    return bps / (1024.0 * 1024.0)


def payload_bytes_of(entries: dict, key: str) -> int:
    row = entries.get(key, {})
    return int(round(float(row.get("payload_bytes", 0.0))))


def style_axes(ax):
    ax.set_facecolor(PLOT_BG)
    ax.spines["top"].set_visible(False)
    ax.spines["right"].set_visible(False)
    ax.spines["left"].set_color(BORDER)
    ax.spines["bottom"].set_color(BORDER)
    ax.tick_params(colors=TEXT_SUB, labelsize=9.2)


def add_card_bg(fig, pos, pad_l=0.072, pad_r=0.018, pad_b=0.054, pad_t=0.044):
    """Draw a sleek rounded dark card behind an axes bbox in figure coords."""
    x0 = pos.x0 - pad_l
    y0 = pos.y0 - pad_b
    w = (pos.x1 - pos.x0) + pad_l + pad_r
    h = (pos.y1 - pos.y0) + pad_b + pad_t
    card = FancyBboxPatch(
        (x0, y0), w, h,
        boxstyle="round,pad=0,rounding_size=0.012",
        transform=fig.transFigure,
        facecolor=CARD_BG, edgecolor=BORDER, linewidth=1.1,
        zorder=-1,
    )
    fig.patches.append(card)


def draw_chart(ctx: dict, j_map: dict, mp_map: dict, cb_map: dict, out_path: Path):
    libs = [
        ("yyjson",    "yyjson",       "yyjson"),
        ("rapidjson", "rapidjson",    "rapidjson"),
        ("jgenc",     "★ json-gen-c", "★ json-gen-c"),
        ("cjson",     "cJSON*",       "cJSON"),
        ("jsonc",     "json-c",       "json-c"),
        ("jansson",   "jansson",      "jansson"),
    ]
    jgc_idx = 2

    m_scalar = [ns_of(j_map, f"BM_{k}_marshal_scalar")       for k, _, _ in libs]
    m_nested = [ns_of(j_map, f"BM_{k}_marshal_nested")       for k, _, _ in libs]
    m_string = [ns_of(j_map, f"BM_{k}_marshal_string_heavy") for k, _, _ in libs]

    u_scalar = [ns_of(j_map, f"BM_{k}_unmarshal_scalar")       for k, _, _ in libs]
    u_nested = [ns_of(j_map, f"BM_{k}_unmarshal_nested")       for k, _, _ in libs]
    u_string = [ns_of(j_map, f"BM_{k}_unmarshal_string_heavy") for k, _, _ in libs]

    u_nested_sel = ns_of(j_map, "BM_jgenc_unmarshal_nested_selected")
    u_string_sel = ns_of(j_map, "BM_jgenc_unmarshal_string_heavy_selected")

    mp_unpack = [
        ns_of(mp_map, "BM_jgenc_msgpack_unpack_scalar"),
        ns_of(mp_map, "BM_jgenc_msgpack_unpack_nested"),
        ns_of(mp_map, "BM_jgenc_msgpack_unpack_string_heavy"),
    ]
    cb_unpack = [
        ns_of(cb_map, "BM_jgenc_cbor_unpack_scalar"),
        ns_of(cb_map, "BM_jgenc_cbor_unpack_nested"),
        ns_of(cb_map, "BM_jgenc_cbor_unpack_string_heavy"),
    ]

    json_bytes = [
        payload_bytes_of(j_map, "BM_jgenc_marshal_scalar"),
        payload_bytes_of(j_map, "BM_jgenc_marshal_nested"),
        payload_bytes_of(j_map, "BM_jgenc_marshal_string_heavy"),
    ]
    mp_bytes = [
        payload_bytes_of(mp_map, "BM_jgenc_msgpack_pack_scalar"),
        payload_bytes_of(mp_map, "BM_jgenc_msgpack_pack_nested"),
        payload_bytes_of(mp_map, "BM_jgenc_msgpack_pack_string_heavy"),
    ]
    cb_bytes = [
        payload_bytes_of(cb_map, "BM_jgenc_cbor_pack_scalar"),
        payload_bytes_of(cb_map, "BM_jgenc_cbor_pack_nested"),
        payload_bytes_of(cb_map, "BM_jgenc_cbor_pack_string_heavy"),
    ]

    # Compute exact summary stats for callout box
    jgc_vs_cjson_wins = sum([
        m_scalar[jgc_idx] < m_scalar[3],
        m_nested[jgc_idx] < m_nested[3],
        m_string[jgc_idx] < m_string[3],
        u_scalar[jgc_idx] < u_scalar[3],
        u_nested[jgc_idx] < u_nested[3],
        u_string[jgc_idx] < u_string[3],
    ])
    jgc_vs_rj_wins = sum([
        m_scalar[jgc_idx] < m_scalar[1],
        m_nested[jgc_idx] < m_nested[1],
        m_string[jgc_idx] < m_string[1],
        u_scalar[jgc_idx] < u_scalar[1],
        u_nested[jgc_idx] < u_nested[1],
        u_string[jgc_idx] < u_string[1],
    ])
    sel_nested_x = u_nested[jgc_idx] / u_nested_sel
    sel_string_x = u_string[jgc_idx] / u_string_sel
    mp_scalar_x  = u_scalar[jgc_idx] / mp_unpack[0]

    plt.rcParams["font.family"] = "DejaVu Sans"
    fig = plt.figure(figsize=(16.5, 9.8), dpi=180, facecolor=BG)

    gs = fig.add_gridspec(
        2, 2,
        left=0.095, right=0.962, top=0.790, bottom=0.095,
        wspace=0.28, hspace=0.50,
        height_ratios=[1.25, 1.0],
    )
    ax_m = fig.add_subplot(gs[0, 0])
    ax_u = fig.add_subplot(gs[0, 1])
    ax_f = fig.add_subplot(gs[1, 0])
    ax_s = fig.add_subplot(gs[1, 1])
    for ax in (ax_m, ax_u, ax_f, ax_s):
        ax.set_zorder(2)

    # Draw aligned rounded card backgrounds behind each panel
    add_card_bg(fig, ax_m.get_position(), pad_l=0.070, pad_r=0.018, pad_b=0.056, pad_t=0.044)
    add_card_bg(fig, ax_u.get_position(), pad_l=0.070, pad_r=0.018, pad_b=0.056, pad_t=0.044)
    add_card_bg(fig, ax_f.get_position(), pad_l=0.070, pad_r=0.018, pad_b=0.054, pad_t=0.068)
    add_card_bg(fig, ax_s.get_position(), pad_l=0.070, pad_r=0.018, pad_b=0.054, pad_t=0.068)

    # ── Header ─────────────────────────────────────────────────────────────
    mhz = ctx.get("mhz_per_cpu", 2200)
    ncpu = ctx.get("num_cpus", 4)
    fig.text(
        0.5, 0.956,
        "json-gen-c v1.2.0 Performance Benchmark",
        ha="center", va="center", fontsize=20, fontweight="bold", color=TEXT_MAIN,
    )
    fig.text(
        0.5, 0.922,
        f"5-run median latency in nanoseconds (lower is better)  •  GCC 13.3 (-O2 -DNDEBUG)  •  {ncpu}× {mhz:.0f} MHz x86_64",
        ha="center", va="center", fontsize=10.3, color=TEXT_SUB,
    )
    # Subtle top divider
    fig.lines.append(plt.Line2D([0.025, 0.975], [0.896, 0.896], transform=fig.transFigure, color="#21262D", lw=1.1))

    y = np.arange(len(libs))
    bar_h = 0.255

    for ax in (ax_m, ax_u):
        ax.axhspan(jgc_idx - 0.44, jgc_idx + 0.44, facecolor=ROW_HL, edgecolor=ROW_HL_EC, linewidth=0.8, alpha=0.85, zorder=1)

    # ── Panel A: JSON Marshal ──────────────────────────────────────────────
    style_axes(ax_m)
    ax_m.xaxis.grid(True, linestyle="--", alpha=0.65, color=GRID_COL, zorder=0)
    ax_m.set_axisbelow(True)

    b1 = ax_m.barh(y - bar_h, m_scalar, bar_h, label="Scalar (6 fields)",       color=C_BLUE,   edgecolor=BG, linewidth=0.5, zorder=3)
    b2 = ax_m.barh(y,         m_nested, bar_h, label="Nested (12 fields)",      color=C_GREEN,  edgecolor=BG, linewidth=0.5, zorder=3)
    b3 = ax_m.barh(y + bar_h, m_string, bar_h, label="String-Heavy (8 fields)", color=C_ORANGE, edgecolor=BG, linewidth=0.5, zorder=3)

    ax_m.set_yticks(y)
    ax_m.set_yticklabels([lbl_m for _, lbl_m, _ in libs], fontsize=9.8, color=TEXT_VAL)
    ax_m.get_yticklabels()[jgc_idx].set_fontweight("bold")
    ax_m.get_yticklabels()[jgc_idx].set_color(C_BLUE)
    ax_m.invert_yaxis()
    m_max = max(m_scalar + m_nested + m_string)
    ax_m.set_xlim(0, m_max * 1.24)
    ax_m.set_xlabel("Latency (ns) — lower is better", fontsize=9.2, color=TEXT_SUB, labelpad=5)
    ax_m.set_title("A. JSON Marshal (Serialize)", fontsize=11.8, fontweight="bold", color=TEXT_MAIN, pad=12, loc="left")

    for bars in (b1, b2, b3):
        for idx, bar in enumerate(bars):
            val = bar.get_width()
            fw = "bold" if idx == jgc_idx else "normal"
            tc = TEXT_MAIN if idx == jgc_idx else TEXT_VAL
            ax_m.text(val + m_max * 0.015, bar.get_y() + bar.get_height() / 2, f"{int(round(val))} ns",
                      va="center", ha="left", fontsize=8.1, fontweight=fw, color=tc, zorder=5)

    # ── Panel B: JSON Unmarshal ────────────────────────────────────────────
    style_axes(ax_u)
    ax_u.xaxis.grid(True, linestyle="--", alpha=0.65, color=GRID_COL, zorder=0)
    ax_u.set_axisbelow(True)

    u1 = ax_u.barh(y - bar_h, u_scalar, bar_h, color=C_BLUE,   edgecolor=BG, linewidth=0.5, zorder=3)
    u2 = ax_u.barh(y,         u_nested, bar_h, color=C_GREEN,  edgecolor=BG, linewidth=0.5, zorder=3)
    u3 = ax_u.barh(y + bar_h, u_string, bar_h, color=C_ORANGE, edgecolor=BG, linewidth=0.5, zorder=3)

    ax_u.set_yticks(y)
    ax_u.set_yticklabels([lbl_u for _, _, lbl_u in libs], fontsize=9.8, color=TEXT_VAL)
    ax_u.get_yticklabels()[jgc_idx].set_fontweight("bold")
    ax_u.get_yticklabels()[jgc_idx].set_color(C_BLUE)
    ax_u.invert_yaxis()
    u_max = max(u_scalar + u_nested + u_string)
    ax_u.set_xlim(0, u_max * 1.24)
    ax_u.set_xlabel("Latency (ns) — lower is better", fontsize=9.2, color=TEXT_SUB, labelpad=5)
    ax_u.set_title("B. JSON Unmarshal (Deserialize)", fontsize=11.8, fontweight="bold", color=TEXT_MAIN, pad=12, loc="left")

    for bars in (u1, u2, u3):
        for idx, bar in enumerate(bars):
            val = bar.get_width()
            fw = "bold" if idx == jgc_idx else "normal"
            tc = TEXT_MAIN if idx == jgc_idx else TEXT_VAL
            ax_u.text(val + u_max * 0.015, bar.get_y() + bar.get_height() / 2, f"{int(round(val))} ns",
                      va="center", ha="left", fontsize=8.1, fontweight=fw, color=tc, zorder=5)

    # Summary callout card in clean upper-right open area of Panel B
    callout = (
        f"★ json-gen-c beats cJSON on {jgc_vs_cjson_wins}/6 JSON benchmarks\n"
        f"   and beats rapidjson on {jgc_vs_rj_wins}/6 JSON benchmarks.\n"
        f"   Selective: Nested {int(round(u_nested_sel))} ns ({sel_nested_x:.2f}×) · String {int(round(u_string_sel))} ns ({sel_string_x:.2f}×)\n"
        f"   MessagePack Scalar Unpack: {int(round(mp_unpack[0]))} ns ({mp_scalar_x:.1f}× vs JSON)"
    )
    ax_u.text(
        0.98, 0.96, callout,
        transform=ax_u.transAxes,
        ha="right", va="top", fontsize=8.1, color="#A5D6FF", linespacing=1.42,
        bbox=dict(boxstyle="round,pad=0.50", facecolor="#13233A", edgecolor="#388BFD", lw=1.0),
        zorder=6,
    )

    # Shared Legend cleanly centered in strip between header divider and Panel A/B cards
    handles, labels = ax_m.get_legend_handles_labels()
    leg_top = fig.legend(
        handles, labels,
        loc="upper center", bbox_to_anchor=(0.515, 0.885),
        ncol=3, frameon=True, facecolor=CARD_BG, edgecolor=BORDER,
        fontsize=9.5, columnspacing=2.2,
    )
    for txt in leg_top.get_texts():
        txt.set_color(TEXT_MAIN)

    # ── Panel C: Multi-Format Decode Speed ─────────────────────────────────
    workloads = ["Scalar\n(6 fields)", "Nested\n(12 fields)", "String-Heavy\n(8 fields)"]
    x = np.arange(len(workloads))
    w = 0.19

    style_axes(ax_f)
    ax_f.yaxis.grid(True, linestyle="--", alpha=0.65, color=GRID_COL, zorder=0)
    ax_f.set_axisbelow(True)

    jgc_u = [u_scalar[jgc_idx], u_nested[jgc_idx], u_string[jgc_idx]]
    x_jf = np.array([x[0] - 1.0 * w, x[1] - 1.5 * w, x[2] - 1.5 * w])
    x_js = np.array([x[1] - 0.5 * w, x[2] - 0.5 * w])
    x_mp = np.array([x[0] + 0.0 * w, x[1] + 0.5 * w, x[2] + 0.5 * w])
    x_cb = np.array([x[0] + 1.0 * w, x[1] + 1.5 * w, x[2] + 1.5 * w])

    r_jf = ax_f.bar(x_jf, jgc_u,                         w, label="JSON (Full)",      color=C_BLUE,   edgecolor=BG, linewidth=0.5, zorder=3)
    r_js = ax_f.bar(x_js, [u_nested_sel, u_string_sel],  w, label="JSON (Selective)", color=C_CYAN,   edgecolor=BG, linewidth=0.5, zorder=3)
    r_mp = ax_f.bar(x_mp, mp_unpack,                     w, label="MessagePack",      color=C_GREEN,  edgecolor=BG, linewidth=0.5, zorder=3)
    r_cb = ax_f.bar(x_cb, cb_unpack,                     w, label="CBOR (RFC 8949)",  color=C_PURPLE, edgecolor=BG, linewidth=0.5, zorder=3)

    ax_f.set_xticks(x)
    ax_f.set_xticklabels(workloads, fontsize=9.5, color=TEXT_VAL)
    f_max = max(jgc_u + mp_unpack + cb_unpack)
    ax_f.set_ylim(0, f_max * 1.22)
    ax_f.set_ylabel("Decode Latency (ns) — lower is better", fontsize=9.2, color=TEXT_SUB)
    ax_f.set_title("C. json-gen-c Multi-Format Decode Latency (Same Schema)", fontsize=11.4, fontweight="bold", color=TEXT_MAIN, pad=30, loc="left")

    leg_f = ax_f.legend(
        loc="lower left", bbox_to_anchor=(0.0, 1.01),
        ncol=4, frameon=False, fontsize=8.3, columnspacing=1.1, handlelength=1.4,
    )
    for txt in leg_f.get_texts():
        txt.set_color(TEXT_VAL)

    for bars in (r_jf, r_js, r_mp, r_cb):
        for bar in bars:
            val = bar.get_height()
            ax_f.text(bar.get_x() + bar.get_width() / 2, val + f_max * 0.022, f"{int(round(val))}",
                      ha="center", va="bottom", fontsize=8.3, fontweight="bold", color=TEXT_MAIN, zorder=5)

    # ── Panel D: Wire Payload Size ─────────────────────────────────────────
    style_axes(ax_s)
    ax_s.yaxis.grid(True, linestyle="--", alpha=0.65, color=GRID_COL, zorder=0)
    ax_s.set_axisbelow(True)

    w2 = 0.24
    s_j  = ax_s.bar(x - w2, json_bytes, w2, label="JSON (compact)",  color=C_BLUE,   edgecolor=BG, linewidth=0.5, zorder=3)
    s_mp = ax_s.bar(x,      mp_bytes,   w2, label="MessagePack",     color=C_GREEN,  edgecolor=BG, linewidth=0.5, zorder=3)
    s_cb = ax_s.bar(x + w2, cb_bytes,   w2, label="CBOR (RFC 8949)", color=C_PURPLE, edgecolor=BG, linewidth=0.5, zorder=3)

    ax_s.set_xticks(x)
    ax_s.set_xticklabels(workloads, fontsize=9.5, color=TEXT_VAL)
    s_max = max(json_bytes + mp_bytes + cb_bytes)
    ax_s.set_ylim(0, s_max * 1.28)
    ax_s.set_ylabel("Serialized Wire Size (bytes)", fontsize=9.2, color=TEXT_SUB)
    ax_s.set_title("D. Serialized Payload Size (JSON vs. Binary Formats)", fontsize=11.4, fontweight="bold", color=TEXT_MAIN, pad=30, loc="left")

    leg_s = ax_s.legend(
        loc="lower left", bbox_to_anchor=(0.0, 1.01),
        ncol=3, frameon=False, fontsize=8.5, columnspacing=1.5, handlelength=1.4,
    )
    for txt in leg_s.get_texts():
        txt.set_color(TEXT_VAL)

    for idx, bar in enumerate(s_j):
        v = int(bar.get_height())
        ax_s.text(bar.get_x() + bar.get_width() / 2, v + s_max * 0.020, f"{v} B",
                  ha="center", va="bottom", fontsize=8.4, fontweight="bold", color=TEXT_MAIN, zorder=5)
    for idx, bar in enumerate(s_mp):
        v = int(bar.get_height())
        pct = round((1.0 - v / json_bytes[idx]) * 100)
        ax_s.text(bar.get_x() + bar.get_width() / 2, v + s_max * 0.020, f"{v} B\n(-{pct}%)",
                  ha="center", va="bottom", fontsize=7.9, fontweight="bold", color="#7EE787", zorder=5)
    for idx, bar in enumerate(s_cb):
        v = int(bar.get_height())
        pct = round((1.0 - v / json_bytes[idx]) * 100)
        ax_s.text(bar.get_x() + bar.get_width() / 2, v + s_max * 0.020, f"{v} B\n(-{pct}%)",
                  ha="center", va="bottom", fontsize=7.9, fontweight="bold", color="#D2A8FF", zorder=5)

    # Footnote
    fig.text(
        0.5, 0.018,
        "* cJSON marshal times cJSON_PrintUnformatted() on a pre-built DOM tree; yyjson/jansson/json-c build & serialize a DOM per iteration; "
        "rapidjson streams via Writer; json-gen-c marshals typed C structs into a reused sstr_t buffer.",
        ha="center", va="center", fontsize=8.2, color=TEXT_SUB, style="italic",
    )

    out_path.parent.mkdir(parents=True, exist_ok=True)
    fig.savefig(out_path, dpi=180, facecolor=BG)
    plt.close(fig)
    print(f"Wrote {out_path}")


def print_markdown_summary(j_map: dict, mp_map: dict, cb_map: dict):
    libs = [
        ("yyjson",    "**yyjson**"),
        ("rapidjson", "**rapidjson**"),
        ("jgenc",     "**★ json-gen-c**"),
        ("cjson",     "cJSON*"),
        ("jsonc",     "json-c"),
        ("jansson",   "jansson"),
    ]
    print("\n=== MARSHAL (medians) ===")
    for k, label in libs:
        print(
            f"| {label} "
            f"| {ns_of(j_map, f'BM_{k}_marshal_scalar'):.0f} ns ({mib_s_of(j_map, f'BM_{k}_marshal_scalar'):.0f} MiB/s) "
            f"| {ns_of(j_map, f'BM_{k}_marshal_nested'):.0f} ns ({mib_s_of(j_map, f'BM_{k}_marshal_nested'):.0f} MiB/s) "
            f"| {ns_of(j_map, f'BM_{k}_marshal_string_heavy'):.0f} ns ({mib_s_of(j_map, f'BM_{k}_marshal_string_heavy'):.0f} MiB/s) |"
        )
    print("\n=== UNMARSHAL (medians) ===")
    for k, label in libs:
        lbl = label.replace("*", "")
        print(
            f"| {lbl} "
            f"| {ns_of(j_map, f'BM_{k}_unmarshal_scalar'):.0f} ns ({mib_s_of(j_map, f'BM_{k}_unmarshal_scalar'):.0f} MiB/s) "
            f"| {ns_of(j_map, f'BM_{k}_unmarshal_nested'):.0f} ns ({mib_s_of(j_map, f'BM_{k}_unmarshal_nested'):.0f} MiB/s) "
            f"| {ns_of(j_map, f'BM_{k}_unmarshal_string_heavy'):.0f} ns ({mib_s_of(j_map, f'BM_{k}_unmarshal_string_heavy'):.0f} MiB/s) |"
        )
    print("\n=== SELECTIVE & ARRAY & BINARY ===")
    print(f"nested_selected:       {ns_of(j_map, 'BM_jgenc_unmarshal_nested_selected'):.0f} ns ({mib_s_of(j_map, 'BM_jgenc_unmarshal_nested_selected'):.0f} MiB/s)")
    print(f"string_heavy_selected: {ns_of(j_map, 'BM_jgenc_unmarshal_string_heavy_selected'):.0f} ns ({mib_s_of(j_map, 'BM_jgenc_unmarshal_string_heavy_selected'):.0f} MiB/s)")
    print(f"array64_marshal:       {ns_of(j_map, 'BM_jgenc_marshal_scalar_array/64')/1000:.1f} us ({mib_s_of(j_map, 'BM_jgenc_marshal_scalar_array/64'):.0f} MiB/s)")
    print(f"array64_unmarshal:     {ns_of(j_map, 'BM_jgenc_unmarshal_scalar_array/64')/1000:.1f} us ({mib_s_of(j_map, 'BM_jgenc_unmarshal_scalar_array/64'):.0f} MiB/s)")
    for w in ("scalar", "nested", "string_heavy"):
        print(
            f"{w}: JSON={payload_bytes_of(j_map, f'BM_jgenc_marshal_{w}')}B | "
            f"MP pack={ns_of(mp_map, f'BM_jgenc_msgpack_pack_{w}'):.0f}ns unpack={ns_of(mp_map, f'BM_jgenc_msgpack_unpack_{w}'):.0f}ns ({payload_bytes_of(mp_map, f'BM_jgenc_msgpack_pack_{w}')}B) | "
            f"CBOR pack={ns_of(cb_map, f'BM_jgenc_cbor_pack_{w}'):.0f}ns unpack={ns_of(cb_map, f'BM_jgenc_cbor_unpack_{w}'):.0f}ns ({payload_bytes_of(cb_map, f'BM_jgenc_cbor_pack_{w}')}B)"
        )


def main():
    p = argparse.ArgumentParser(description="Plot json-gen-c benchmark chart from Google Benchmark JSON.")
    p.add_argument("--json", required=True, type=Path, help="Path to json_bench JSON output")
    p.add_argument("--msgpack", required=True, type=Path, help="Path to msgpack_bench JSON output")
    p.add_argument("--cbor", required=True, type=Path, help="Path to cbor_bench JSON output")
    p.add_argument("--out", default=Path("doc/benchmark_chart.png"), type=Path, help="Output PNG path")
    p.add_argument("--print-markdown", action="store_true", help="Print Markdown tables from measured medians")
    args = p.parse_args()

    ctx, j_map = load_bench_map(args.json)
    _, mp_map = load_bench_map(args.msgpack)
    _, cb_map = load_bench_map(args.cbor)

    draw_chart(ctx, j_map, mp_map, cb_map, args.out)
    if args.print_markdown:
        print_markdown_summary(j_map, mp_map, cb_map)


if __name__ == "__main__":
    sys.exit(main())
