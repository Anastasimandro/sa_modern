#!/usr/bin/env node
// Summarize a GTASA_PERF_LOG JSONL produced with GTASA_PERF_DEEP=1.
// Usage: node tools/perf-deep-report.js <log.jsonl> [--all]
// By default only world gameplay samples are used:
// game.state === 9, menu === 0, cutscene === 0, draw_calls > 500.

const fs = require('fs');

const file = process.argv[2];
const includeAll = process.argv.includes('--all');
if (!file) {
  console.error('usage: node tools/perf-deep-report.js <log.jsonl> [--all]');
  process.exit(1);
}

const lines = fs.readFileSync(file, 'utf8').split(/\r?\n/).filter(Boolean);
const samples = [];
let summary = null;
let deepSamples = 0;
for (const line of lines) {
  let o;
  try {
    o = JSON.parse(line);
  } catch {
    continue;
  }
  if (o.type === 'summary')
    summary = o;
  if (o.type !== 'sample')
    continue;
  if (o.deep)
    deepSamples++;
  const world = o.game.state === 9 && o.game.menu === 0 &&
                o.game.cutscene === 0 && o.draw.draw_calls > 500;
  if (includeAll || world)
    samples.push(o);
}

if (!samples.length) {
  console.error(
      'no samples (world filter: state=9 menu=0 cutscene=0 draws>500)');
  process.exit(1);
}

const totalFrames = samples.reduce((a, s) => a + s.frames, 0);
const totalMs = samples.reduce((a, s) => a + s.interval_ms, 0);
const wmean = (getter) =>
    samples.reduce((a, s) => a + (Number(getter(s)) || 0) * s.frames, 0) /
    totalFrames;
const fmt = (x, d = 2) => Number(x).toFixed(d);

console.log(`=== ${file} ===`);
console.log(
    `samples=${samples.length} (deep=${deepSamples}) frames=${totalFrames} ` +
    `duration=${fmt(totalMs / 1000, 1)}s weightedFPS=${
        fmt((totalFrames * 1000) / totalMs)}`);
if (summary) {
  console.log(
      `summary: duration=${summary.duration_s}s frames=${summary.frames} ` +
      `fps.avg=${summary.fps?.avg} work=${summary.work_ms}ms`);
}
console.log(`work=${fmt(wmean((s) => s.work_ms))}ms wait=${
                fmt(wmean((s) => s.wait_ms))}ms ` +
            `process=${fmt(wmean((s) => s.phases.process))}ms ` +
            `scene=${fmt(wmean((s) => s.phases.scene))}ms ` +
            `present=${fmt(wmean((s) => s.phases.present))}ms ` +
            `draws=${fmt(wmean((s) => s.draw.draw_calls))} ` +
            `prims=${fmt(wmean((s) => s.draw.primitives), 0)} ` +
            `verts=${fmt(wmean((s) => s.draw.vertices), 0)} ` +
            `textures=${fmt(wmean((s) => s.state.texture))} ` +
            `render_states=${fmt(wmean((s) => s.state.render))} ` +
            `state_total=${fmt(wmean((s) => s.state.total))}`);

if (samples.some((s) => s.scene_parts)) {
  const parts = [
    'prep',
    'construct',
    'prerender',
    'world',
    'entities',
    'fading',
    'fade_ents',
    'alpha_edges',
    'roads',
    'water',
    'shadows',
    'shadow_update',
    'shadow_static',
    'shadow_stored',
    'shadow_stencil',
    'plants',
    'effects',
    'postfx',
    'construct_occ',
    'construct_scan',
    'construct_lods',
    'construct_stream',
    'prerender_lods',
    'prerender_vis',
    'building_cb',
    'get_on_screen',
    'is_occluded',
    'scan_setup',
    'proc_streaming',
    'proc_scripts',
    'proc_population',
    'proc_world',
    'proc_camera',
    'pre_peds',
    'pre_rt_shadow',
    'proc_shadow_vol',
    'proc_bld_update',
    'proc_fx',
    'proc_water_pre',
    'proc_pad',
    'proc_pickups',
    'proc_carctrl',
    'rt_shadow_cam',
    'rt_shadow_post',
    'proc_shadow_vol_bld',
    'proc_shadow_vol_veh',
    'vis_build',
    'vis_test',
    'batch_draw',
    'car_setup',
    'car_draw',
    'car_pipe',
    'car_after',
    'fade_call',
    'fade_entity',
    'fade_fade',
    'fade_last',
    'fade_alpha',
    'opaque_first',
    'nonroad',
  ];
  console.log('\nscene parts (ms/frame, own draws and D3D call time):');
  console.log('  part          ms/frame   draws   d3d_ms  remainder');
  for (const p of parts) {
    const ms = wmean((s) => s.scene_parts?.[p] ?? 0);
    const draws = wmean((s) => s.scene_part_draws?.[p] ?? 0);
    const d3d = wmean((s) => s.deep?.scene_part_d3d_ms?.[p] ?? 0);
    console.log(
        `  ${p.padEnd(12)} ${fmt(ms).padStart(8)} ${fmt(draws).padStart(7)} ` +
        `${fmt(d3d, 3).padStart(8)} ${fmt(ms - d3d, 3).padStart(10)}`);
  }
}

const d3dNames = [
  'draw_indexed',
  'draw',
  'draw_up',
  'texture',
  'render_state',
  'tex_stage',
  'sampler',
  'stream',
  'indices',
  'declaration',
  'transform',
  'shader',
  'constants',
  'material',
  'lights',
  'other',
];
if (samples.some((s) => s.deep?.d3d_ms)) {
  console.log('\nd3d call time inside device calls (ms/frame):');
  let total = 0;
  for (const name of d3dNames) {
    const v = wmean((s) => s.deep?.d3d_ms?.[name] ?? 0);
    total += v;
    if (v > 0)
      console.log(`  ${name.padEnd(13)} ${fmt(v, 3)}`);
  }
  console.log(`  ${'sum'.padEnd(13)} ${fmt(total, 3)} (compare scene/work)`);
}

if (samples.some((s) => s.deep?.building)) {
  console.log('\nbuilding stats (per frame):');
  const b = (k) => wmean((s) => s.deep?.building?.[k] ?? 0);
  const meshes = b('meshes');
  const atomics = b('atomics');
  const buckets = b('unique_buckets');
  const textures = b('unique_textures');
  const repeatedDraws = b('repeated_draws');
  const rows = [
    [ 'atomics', atomics ],
    [ 'atomics_culled', b('atomics_culled') ],
    [ 'meshes', meshes ],
    [ 'translucent_meshes', b('translucent_meshes') ],
    [ 'unique_textures', textures ],
    [ 'unique_buckets', buckets ],
    [ 'repeated_atomics', b('repeated_atomics') ],
    [ 'repeated_draws', repeatedDraws ],
  ];
  for (const [k, v] of rows)
    console.log(`  ${k.padEnd(20)} ${fmt(v, 2)}`);
  const ratio = (a, b2) => (b2 > 0 ? fmt(a / b2, 2) : 'n/a');
  console.log(`  meshes/atomic=${ratio(meshes, atomics)} ` +
              `meshes/bucket=${ratio(meshes, buckets)} ` +
              `meshes/texture=${ratio(meshes, textures)} ` +
              `repeated_draws/meshes=${ratio(repeatedDraws, meshes)}`);
}

const stateTotals = new Map();
if (samples.some((s) => s.deep?.top_render_states)) {
  for (const s of samples) {
    for (const pair of s.deep.top_render_states || []) {
      const [id, perFrame] = pair;
      stateTotals.set(id, (stateTotals.get(id) || 0) + perFrame * s.frames);
    }
  }
  const top = [...stateTotals.entries() ]
                  .map(([ id, total ]) => [id, total / totalFrames])
                  .sort((a, b) => b[1] - a[1])
                  .slice(0, 15);
  console.log('\ntop render state ids (per frame):');
  for (const [id, v] of top)
    console.log(`  ${String(id).padStart(3)}  ${fmt(v)}`);
}

if (samples.some((s) => s.draw.occluded_entities !== undefined)) {
  console.log(`\nentity culls/frame: box=${
                  fmt(wmean((s) => s.draw.culled_entities))} ` +
              `occlusion=${fmt(wmean((s) => s.draw.occluded_entities))} ` +
              `mesh=${fmt(wmean((s) => s.draw.culled_meshes))}`);
}

if (samples.some((s) => s.draw.vis_tested !== undefined)) {
  console.log(`visibility/frame: occluders=${
                  fmt(wmean((s) => s.draw.vis_occluders))} ` +
              `triangles=${fmt(wmean((s) => s.draw.vis_triangles), 0)} ` +
              `tested=${fmt(wmean((s) => s.draw.vis_tested))} ` +
              `culled=${fmt(wmean((s) => s.draw.vis_culled))}`);
}

if (samples.some((s) => s.draw.batch_meshes !== undefined)) {
  console.log(`building batch/frame: meshes=${
                  fmt(wmean((s) => s.draw.batch_meshes))} ` +
              `draws=${fmt(wmean((s) => s.draw.batch_draws))} ` +
              `rebuilt_runs=${fmt(wmean((s) => s.draw.batch_rebuilt))} ` +
              `uploaded_kb=${fmt(wmean((s) => s.draw.batch_kb))} ` +
              `atomics=${fmt(wmean((s) => s.draw.batch_atomics ?? 0))} ` +
              `runs=${fmt(wmean((s) => s.draw.batch_runs ?? 0))} ` +
              `prims=${fmt(wmean((s) => s.draw.batch_prims ?? 0), 0)} ` +
              `verts=${fmt(wmean((s) => s.draw.batch_verts ?? 0), 0)}`);
  if (samples.some((s) => Array.isArray(s.draw.batch_reject))) {
    const names = [
      'type',
      'entity_flags',
      'object_flags',
      'tag',
      'model_info',
      'pipeline',
      'geometry',
      'matrix',
      'local_light',
      'cache',
      'no_opaque',
      'mixed',
      'cache_prim',
      'cache_mesh',
      'cache_no_res',
      'cache_lock',
    ];
    const parts = [];
    for (let i = 0; i < names.length; i++) {
      const v =
          wmean((s) => (s.draw.batch_reject ? s.draw.batch_reject[i] : 0));
      if (v > 0)
        parts.push(`${names[i]}=${fmt(v)}`);
    }
    if (parts.length)
      console.log(`batch rejects/frame: ${parts.join(' ')}`);
  }
}

const first = samples[0];
const last = samples[samples.length - 1];
console.log(
    `\ncontext: first player=(${fmt(first.player?.x)},${fmt(first.player?.y)},${
        fmt(first.player?.z)}) ` +
    `clock=${first.clock?.h}:${String(first.clock?.m).padStart(2, '0')} ` +
    `weather=${first.weather?.type} | last player=(${fmt(last.player?.x)},${
        fmt(last.player?.y)},${fmt(last.player?.z)})`);
