#!/usr/bin/env python3
"""Summarize exported BBV Wave 0 captures. Python standard library only."""
import argparse
import csv
import math
from pathlib import Path
import statistics
from collections import defaultdict, Counter

PHASES = ("guest_other hle_slow geometry texture upload submit composite fbwalk "
          "worker_wait audio input asset fade pacing swap overlay").split()

PROBES = ("arm_a6ac0", "arm_a36c0", "arm_29d5c", "arm_9a1fc", "in29_35f44", "in29_82b44", "in29_63e1c", "in29_671f4", "in29_20ea0", "in29_33f7c", "in29_87948", "in29_85044",
    "lr29_29f28", "lr29_29f3c", "lr29_29f70", "lr29_29f8c", "lr29_29fac", "lr29_29fc8", "lr29_2a0a0", "lr29_2a0e4", "lr29_2a110", "lr29_2a1e4", "lr29_2a20c")

def read_capture(path):
    frames, hot = [], Counter()
    section = None
    header = None
    for fields in csv.reader(path.read_text(encoding="utf-8").splitlines()):
        if not fields or fields[0].startswith("#"):
            continue
        if fields[0] in ("frame", "pc"):
            section, header = fields[0], fields
            continue
        if header is None or len(fields) != len(header):
            raise ValueError(f"{path}: invalid row: {fields!r}")
        r = dict(zip(header, fields))
        if section == "frame":
            frames.append({k: v if k in ("scene", "level") else int(v) for k, v in r.items()})
        else:
            hot[int(r["pc"], 16)] += int(r["samples"])
    if not frames:
        raise ValueError(f"{path}: no frames")
    for r in frames:
        # Exclusive scope accounting + previous collection time should cover the interval.
        if abs(sum(r.get(p+"_us",0) for p in [*PHASES,*PROBES]) + r["telemetry_us"] - r["frame_us"]) > 100:
            raise ValueError(f"{path}: invalid phase accounting at frame {r['frame']}")
    return frames, hot

def percentile(x, p):
    return sorted(x)[max(0, math.ceil(p*len(x))-1)]

def scheduler(rows):
    # Kernel counters can update in bursts and wrap. Compare whole runs
    # across adjacent samples only, never infer idle from one long frame.
    def tick(r):
        return r.get("capture_tick", r["frame"])
    adj = [(a,b) for a,b in zip(rows,rows[1:]) if tick(b)==tick(a)+1]
    main = [(a,b) for a,b in adj if a.get("main_run_valid") and b.get("main_run_valid")]
    system = [(a,b) for a,b in adj if a.get("system_valid") and b.get("system_valid")]
    def total(pairs, key):
        return sum((b[key]-a[key]) & 0xffffffff for a,b in pairs)
    def wall(pairs):
        return sum(b["frame_us"] for _,b in pairs)
    if wall(main):
        ratio = total(main,"main_run_clocks_low") / wall(main)
        print(f"  Main thread run/wall estimate: {100*ratio:.2f}% over {len(main)} intervals")
        if "main_core" in rows[0]:
            cores = Counter(b["main_core"] for _,b in main)
            masks = sorted({hex(b["affinity_mask"]) for _,b in main})
            print(f"  Main thread core samples {dict(cores)}, affinity {masks}, "
                  f"migrations={total(main,'main_migrations')}, "
                  f"thread preemptions={total(main,'main_preempts')}, "
                  f"interrupt preemptions={total(main,'main_interrupts')}")
    if wall(system):
        for i in range(3):
            idle = total(system, f"cpu{i}_idle_low")
            fraction = idle / wall(system)
            estimate = f"{100*fraction:.2f}%" if 0 < fraction <= 1 else "unconfirmed"
            print(f"  CPU{i} system idle estimate {estimate}, "
                  f"switches={total(system, f'cpu{i}_switches')} over {len(system)} intervals")
    elif "system_valid" in rows[0]:
        print("  System idle counters unavailable or no consecutive samples")
    if "sleep_calls" in rows[0]:
        print(f"  Explicit SDK delays via SDL: {sum(r['sleep_calls'] for r in rows)} calls, "
              f"requested/elapsed mean {statistics.mean(r['sleep_request_us'] for r in rows)/1000:.3f}/"
              f"{statistics.mean(r['sleep_elapsed_us'] for r in rows)/1000:.3f} ms (within phases)")
    waits = [r["pacing_us"]+r["worker_wait_us"]+r["swap_us"] for r in rows]
    print(f"  Pacing + worker wait + swap mean/P95 = {statistics.mean(waits)/1000:.3f}/"
          f"{percentile(waits,.95)/1000:.3f} ms (wall time, includes CPU work)")


def affinity_comparison(rows):
    """Compare adjacent pairs in a single capture, skipping transition frames."""
    if not any(r.get("affinity_trial",0) for r in rows):
        return
    if any(r["affinity_trial"] < 0 for r in rows):
        print("  Affinity test invalid: unsupported initial mask or API failure")
        return
    if len(rows)!=600 or any(r["capture_tick"]!=i+1 for i,r in enumerate(rows)):
        print("  Affinity test incomplete: repeat a continuous 600-frame capture")
        return
    order = "ABBABAABABBA"
    for i,r in enumerate(rows):
        pin = order[i//50]=="B"
        if (r["affinity_trial"]!=1+pin or not r["main_run_valid"] or
            r["affinity_mask"]!=(0x10000 if pin else 0x70000) or
            (pin and r["main_core"]!=0)):
            print("  Affinity test invalid: schedule or observed mask/core mismatch")
            return
    conditions = ("level","scene","gameplay","fps_mode","width","height","workers")
    if len({tuple(r[k] for k in conditions) for r in rows})!=1:
        print("  Affinity test invalid: scene, mode or worker count changed")
        return
    clocks={(r["cpu_mhz"],r["gpu_mhz"]) for r in rows if r["cpu_mhz"]>0 and r["gpu_mhz"]>0}
    if len(clocks)>1:
        print("  Affinity test invalid: reported CPU or GPU clock changed")
        return
    blocks=[rows[i+5:i+50] for i in range(0,600,50)]
    def mean(block,key="frame_us"):
        return statistics.mean(r[key] for r in block)
    print("  Affinity comparison, excluding the first 5 frames per block")
    for key,name in (("A","Auto"),("B","CPU0")):
        selected = [b for label,b in zip(order,blocks) if label==key]
        group = [r for b in selected for r in b]
        migrations = sum((b[-1]["main_migrations"]-b[0]["main_migrations"]) & 0xffffffff
                         for b in selected)
        print(f"    {name}: n={len(group)}, {1e6/mean(group):.2f} FPS, "
              f"mean/P95 {mean(group)/1000:.3f}/{percentile([r['frame_us'] for r in group],.95)/1000:.3f} ms, "
              f"{migrations/(len(group)-len(selected)):.2f} migrations/frame, "
              f"{mean(group,'tris'):.1f} tris, wait {mean(group,'worker_wait_us')/1000:.3f} ms")
    # A fixed view is still required. Counts alone cannot control for game logic.
    differences=[]
    for i in range(0,12,2):
        a,b=blocks[i:i+2]
        if order[i]=="B":
            a,b=b,a
        if any(abs(mean(a,k)-mean(b,k))>max(1,.05*max(mean(a,k),mean(b,k)))
               for k in ("tris","draw_calls")):
            continue
        differences.append((mean(b)-mean(a))/1000)
    if len(differences)<4:
        print("    Too few similar pairs. Repeat without moving the camera.")
    else:
        print(f"    CPU0 minus Auto, median of {len(differences)} comparable pairs: "
              f"{statistics.median(differences):+.3f} ms, CPU0 faster in "
              f"{sum(d<0 for d in differences)}/{len(differences)} pairs")


def sweep_pairs(rows):
    """Disjoint adjacent AB/BA pairs. Do not select by timing or job success."""
    by_tick={r["capture_tick"]:r for r in rows if r.get("sweep_trial") in (1,2)}
    result=[]
    for t in sorted(by_tick):
        if not (t&1) or t+1 not in by_tick:
            continue
        a,b=by_tick[t],by_tick[t+1]
        if a["sweep_trial"]==2:
            a,b=b,a
        if a["sweep_trial"]!=1 or b["sweep_trial"]!=2:
            continue
        if any(a[k]!=b[k] for k in ("level","scene","gameplay","fps_mode","width","height")):
            continue
        if min(a["sweep_total"],b["sweep_total"])<96 or min(a["collision_calls"],b["collision_calls"])==0:
            continue
        if any(abs(a[k]-b[k])>max(1,.1*max(a[k],b[k])) for k in
               ("sweep_total","collision_calls","faces_native","dot_calls","tris","draw_calls")):
            continue
        result.append((a,b))
    return result


def report_sweep(rows):
    if not any(r.get("sweep_trial") in (1,2) for r in rows):
        return
    pairs=sweep_pairs(rows)
    queued=sum(b["sweep_queued"]>0 for a,b in pairs)
    print(f"  Collision queue test: {len(pairs)} adjacent matched pairs, {queued} with queued work")
    if len(pairs)<10 or queued<10:
        print("    Insufficient matched work to compare the worker. Repeat on a dense section.")
        return
    for key in ("collision_us","lr29_29f8c_us","frame_us"):
        delta=[b[key]-a[key] for a,b in pairs]
        print(f"    {key} worker enabled minus local, median {statistics.median(delta)/1000:+.3f} ms, "
              f"worker faster in {sum(x<0 for x in delta)}/{len(pairs)} pairs")


def draw_pairs(rows, trial='draw_trial'):
    """Require complete ABBA blocks after warm-up and comparable workloads."""
    by_tick={r["capture_tick"]:r for r in rows if r.get(trial) in (1,2)}
    pairs=[]
    for tick in sorted(by_tick):
        if tick<=32 or (tick-1)%4:
            continue
        block=[by_tick.get(tick+i) for i in range(4)]
        if None in block or [r[trial] for r in block]!=[1,2,2,1]:
            continue
        if any(len({r[k] for r in block})!=1 for k in
               ("level","scene","gameplay","fps_mode","width","height","workers")):
            continue
        # Skip loading, shader compilation and invalid snapshots. Never
        # filter on time or on the number of experimental-path hits.
        if any(r["asset_calls"] or r["shader_compiles"] or not r["flux_valid"]
               or r["fast_tris"]<30 for r in block):
            continue
        if any(max(v)-min(v)>max(1,.1*max(v)) for v in
               ([r[k] for r in block] for k in ("tris","fast_tris","draw_calls"))):
            continue
        if trial=="math_trial":
            if any(r.get("sweep_trial") or r.get("draw_trial") or
                   r.get("affinity_trial") for r in block):
                continue
            if any(max(v)-min(v)>max(2,.1*max(v)) for v in
                   ([r[k] for r in block] for k in ("collision_calls","sweep_total"))):
                continue
        pairs.extend(((block[0],block[1]),(block[3],block[2])))
    return pairs


def report_draw(rows):
    if not any(r.get("draw_trial") for r in rows):
        return
    pairs=draw_pairs(rows)
    print(f"  Draw setup ABBA after 32 warm-up ticks: {len(pairs)} matched pairs")
    if not pairs:
        print("    No complete comparable blocks")
        return
    med=statistics.median
    hits=sum(b["draw_hits"] for _,b in pairs)
    eligible=sum(b["fast_tris"] for _,b in pairs)
    print(f"    Reused {hits}/{eligible} textured submissions ({100*hits/eligible:.1f}%)")
    for name,metric in (("Geometry + texture",lambda r:r["geometry_us"]+r["texture_us"]),
                        ("Frame",lambda r:r["frame_us"])):
        a,b=([metric(pair[i])/1000 for pair in pairs] for i in (0,1))
        delta=[y-x for x,y in zip(a,b)]
        print(f"    {name} A/B median {med(a):.3f}/{med(b):.3f} ms, "
              f"P95 {percentile(a,.95):.3f}/{percentile(b,.95):.3f} ms, "
              f"paired B-A {med(delta):+.3f} ms, B faster {sum(d<0 for d in delta)}/{len(delta)}")
    if len(pairs)<50 or not hits:
        print("    Insufficient comparable work for a conclusion")


def report_math(rows):
    if not any(r.get("math_trial") for r in rows):
        return
    pairs=draw_pairs(rows,"math_trial")
    print(f"  Vita scene math ABBA after warm-up: {len(pairs)} matched pairs")
    if not pairs:
        return
    for key in ("matrix3_calls","rows3_calls","rows4_calls","scene_gets"):
        print(f"    {key} B/frame {statistics.mean(b[key] for _,b in pairs):.1f}")
    group=[p+"_us" for p in PROBES if p.startswith(("arm_29d5c","in29_","lr29_"))]
    measures=[("29D5C group",lambda r:sum(r[k] for k in group))]
    measures.extend((key,lambda r,k=key:r[k]) for key in
                    ("lr29_29f3c_us","lr29_29f8c_us","arm_9a1fc_us","guest_other_us","frame_us"))
    for name,metric in measures:
        x,y=([metric(pair[i])/1000 for pair in pairs] for i in (0,1))
        delta=[b-a for a,b in zip(x,y)]
        print(f"    {name} A/B mean {statistics.mean(x):.3f}/{statistics.mean(y):.3f} ms, "
              f"P95 {percentile(x,.95):.3f}/{percentile(y,.95):.3f} ms, "
              f"paired median B-A {statistics.median(delta):+.3f} ms, "
              f"B faster {sum(d<0 for d in delta)}/{len(delta)}")
    print("    All post-warm-up frames including spikes")
    for trial in (1,2):
        v=[r["frame_us"] for r in rows if r["math_trial"]==trial]
        print(f"    {'AB'[trial-1]} over 33.33 ms: {sum(t>33333 for t in v)}/{len(v)}")
    if len(pairs)<50:
        print("    Too few matched pairs for a conclusion")


def print_group(label, rows):
    times = [r["frame_us"] for r in rows]
    avg = statistics.mean(times)
    worst = sorted(times, reverse=True)[:max(1, math.ceil(len(times)*.01))]
    print(f"\n{label}: {len(rows)} frames")
    print(f"  FPS={1e6/avg:.2f}  1% low={1e6/statistics.mean(worst):.2f}  "
          f"median/P95/P99/max={statistics.median(times)/1000:.2f}/"
          f"{percentile(times,.95)/1000:.2f}/{percentile(times,.99)/1000:.2f}/{max(times)/1000:.2f} ms")
    print(f"  >33.33ms: {sum(t>33334 for t in times)}/{len(times)}; "
          f">16.67ms: {sum(t>16667 for t in times)}/{len(times)}")
    scheduler(rows)
    if "sweep_total" in rows[0]:
        report_sweep(rows)
        def total(key):
            return sum(r[key] for r in rows)
        print(f"  20098 within 29F8C: {total('collision_us')/len(rows)/1000:.3f} ms/frame, "
              f"{total('collision_calls')/len(rows):.1f} calls/frame, "
              f"longest call {max(r['collision_peak_us'] for r in rows)/1000:.3f} ms")
        print(f"  Native rejections {total('sweep_skipped')}/{total('sweep_total')}, "
              f"worker rejections {total('sweep_worker')}, queued {total('sweep_queued')}, "
              f"native face setups {total('faces_native')}")
        normalized=total("vector_calls")+2*total("faces_native")
        print(f"  Vector operations incl. fused edges/frame: {normalized/len(rows):.1f}")
        for r in sorted(rows,key=lambda x:x["other_gap_us"],reverse=True)[:3]:
            print(f"  guest_other interval #{r['frame']}: {r['other_gap_us']/1000:.3f} ms "
                  f"between samples 0x{r['other_from']:08X} and 0x{r['other_to']:08X} "
                  "(0 = phase boundary)")
            if "gap_count" in r:
                names=["frame/sample"]+PHASES+PROBES
                print(f"    {names[r['gap_before']]} -> {names[r['gap_after']]}, "
                      f"{r['gap_count']} dispatches, first/last "
                      f"0x{r['gap_first']:08X}/0x{r['gap_last']:08X}")
    if "mesh_sent" in rows[0]:
        sent=sum(r["mesh_sent"] for r in rows)
        used=sum(r["mesh_uses"] for r in rows)
        print(f"  Early projection vertices queued={sent}, results consumed={used}, "
              f"frames with useful work={sum(r['mesh_uses']>0 for r in rows)}")
        print(f"  Native dots/frame={statistics.mean(r['dot_calls'] for r in rows):.1f}, "
              f"orthographic projections/frame={statistics.mean(r['ortho_calls'] for r in rows):.1f}")
    if "batched_calls" in rows[0]:
        batched=sum(r["batched_calls"] for r in rows)
        zero=sum(r["zero_calls"] for r in rows)
        jobs=sum(r["job_vertices"] for r in rows)
        vertices=sum(r["fast_tris"] for r in rows)*3
        print(f"  D2914 batched {batched}/{zero}, native vector calls/frame "
              f"{statistics.mean(r['vector_calls'] for r in rows):.1f}")
        print(f"  Worker vertices {jobs}/{vertices} fast textured vertices, "
              f"{sum(bool(r['job_vertices']) for r in rows)} frames with geometry jobs")
        top=sorted(rows,key=lambda r:r["scene_longest_us"],reverse=True)[:3]
        for r in top:
            target=f"call 0x{r['scene_target']:08X}" if r['scene_target'] else "outside tagged calls"
            print(f"  29D5C longest exclusive interval #{r['frame']}: "
                  f"{r['scene_longest_us']/1000:.3f} ms ({target})")
    if "zero_calls" in rows[0]:
        print(f"  D2914 fast calls/frame: {statistics.mean(r['zero_calls'] for r in rows):.1f}")
        clocks = Counter(tuple(r[k+"_mhz"] for k in ("cpu","gpu","bus","xbar"))
                         for r in rows if r["cpu_mhz"])
        for values,n in clocks.items():
            print(f"  Reported CPU/GPU/bus/Xbar MHz: {values} ({n} samples)")
    if "vertex_reuses" in rows[0]:
        print(f"  Inlined vertex hits/frame {statistics.mean(r['vertex_reuses'] for r in rows):.1f}, "
              f"single-pass GPU triangles/frame {statistics.mean(r['fast_tris'] for r in rows):.1f}")
    if "gpu_tris" in rows[0]:
        print(f"  GPU projected tris/frame {statistics.mean(r['gpu_tris'] for r in rows):.1f}, "
              f"additional GPU lighting tris/frame {statistics.mean(r['lum_tris'] for r in rows):.1f}, "
              f"native affine calls/frame {statistics.mean(r['affine_calls'] for r in rows):.1f}")
        print("  pickup.prs cache hits:", sum(r["pickup_hits"] for r in rows))
    phases = PHASES + [p for p in PROBES if p+"_us" in rows[0]]
    if "arm_29d5c" in phases:
        group = [p+"_us" for p in phases if p.startswith(("arm_29d5c","in29_","lr29_"))]
        def subtotal(r):
            return sum(r[k] for k in group)
        print(f"  29D5C grouped timers: {statistics.mean(map(subtotal,rows))/1000:.3f} ms")
        for low,high in ((0,200),(200,400),(400,600),(600,1<<32)):
            bucket = [r for r in rows if low <= r["tris"] < high and r["fade_us"] < 1000]
            if len(bucket)<5:
                continue
            ft = [r["frame_us"] for r in bucket]
            label_range = f"{low}-{high-1}" if high<1000 else "600+"
            print(f"  {label_range} tris, fade <1 ms, n={len(ft)}: "
                  f"mean/P95 {statistics.mean(ft)/1000:.2f}/{percentile(ft,.95)/1000:.2f} ms, "
                  f"29D5C group {statistics.mean(map(subtotal,bucket))/1000:.2f} ms")
    avg_phases = sorted(((statistics.mean(r[p+"_us"] for r in rows), p) for p in phases), reverse=True)
    print("  Exclusive wall time (mean / P95 ms):")
    for mean,p in avg_phases:
        print(f"    {p:14} {mean/1000:7.3f} / {percentile([r[p+'_us'] for r in rows],.95)/1000:7.3f}")
    print(f"    {'telemetry':14} {statistics.mean(r['telemetry_us'] for r in rows)/1000:7.3f}")
    v = [r for r in rows if r["flux_valid"]]
    if v:
        print(f"  FluxGL: draw calls={statistics.mean(r['draw_calls'] for r in v):.1f}/frame, "
              f"shader compiles={sum(r['shader_compiles'] for r in v)}, "
              f"layout misses={sum(r['layout_misses'] for r in v)}")
    else:
        print("  FluxGL stats unavailable (verify FLUX_PROFILER=1)")
    print(f"  Uploaded {sum(r['upload_bytes'] for r in rows)/1048576:.2f} MiB; "
          f"worker wait P95={percentile([r['worker_wait_us'] for r in rows],.95)/1000:.3f} ms; "
          f"audio missing={sum(r['audio_missing_samples'] for r in rows)} samples")
    print(f"  Guest heap max={max(r['heap_bytes'] for r in rows)/1048576:.2f} MiB; "
          f"VRAM min free={min(r['vram_free'] for r in rows)/1048576:.2f} MiB")
    print("  Worst frames:")
    for r in sorted(rows,key=lambda r:r["frame_us"],reverse=True)[:5]:
        causes=sorted(phases,key=lambda p:r[p+"_us"],reverse=True)[:3]
        print(f"    #{r['frame']:3} {r['frame_us']/1000:7.2f} ms  " +
              ", ".join(f"{p} {r[p+'_us']/1000:.2f}" for p in causes))

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("captures", type=Path, nargs="+")
    args=parser.parse_args()
    for path in args.captures:
        rows, hot=read_capture(path)
        print(f"\n=== {path} ===")
        affinity_comparison(rows)
        groups=defaultdict(list)
        for r in rows:
            groups[(r["level"],r["gameplay"],r["scene"],r["fps_mode"],r["width"],r["height"])].append(r)
        for k, v in groups.items():
            name, game, scene, mode,w,h=k
            report_draw(v)
            report_math(v)
            print_group(f"{name} {'gameplay' if game else 'other'} scene={scene} mode={mode} {w}x{h}",v)
        print("\nHot sampled dispatch targets (frequency only, direct calls invisible):")
        for pc, n in hot.most_common(25): print(f"  0x{pc:08X} {n}")
if __name__ == "__main__":
    main()
