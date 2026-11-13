// グラフ（Chart.js 4.6.1。vendor/chart.umd.min.js が先に読み込まれ、Chart が置かれている）の包み。
// 横は時刻（UNIX ミリ秒）の数の軸。色は CSS の変数から読む（明るい・暗いの設定に合わせる）。
import { fmtClock, fmtTime } from './api.js';

const PALETTE = ['--c1', '--c2', '--c3', '--c4', '--c5'];
const css = (name) => getComputedStyle(document.documentElement).getPropertyValue(name).trim();

/// 時刻の列と値の列から点の列を作る。間が step の 3 倍より空いた所は線を切る（止まっていた間）
export function toPoints(t, values, stepMs) {
  const out = [];
  for (let i = 0; i < t.length; ++i) {
    if (i > 0 && stepMs && t[i] - t[i - 1] > stepMs * 3) out.push({ x: t[i - 1] + stepMs, y: null });
    out.push({ x: t[i], y: values[i] });
  }
  return out;
}

export class LineChart {
  /**
   * @param canvas 描く canvas
   * @param lines  [{ label, dashed }]（線ごと）
   * @param opts   { max }（縦の軸の上限。無ければ値に合わせる）
   */
  constructor(canvas, lines, opts = {}) {
    this.withDate = false;
    const text = css('--muted'), grid = css('--line');
    this.chart = new Chart(canvas, {
      type: 'line',
      data: {
        datasets: lines.map((l, i) => {
          const color = css(PALETTE[i % PALETTE.length]);
          return { label: l.label, data: [], borderColor: color, backgroundColor: color, borderWidth: 1.5,
                   borderDash: l.dashed ? [4, 3] : [], pointRadius: 0, tension: 0, spanGaps: false };
        }),
      },
      options: {
        animation: false, parsing: false, normalized: true, responsive: true, maintainAspectRatio: false,
        interaction: { mode: 'nearest', axis: 'x', intersect: false },
        scales: {
          x: { type: 'linear', grid: { color: grid },
               ticks: { color: text, maxTicksLimit: 6, callback: (v) => fmtClock(v, this.withDate) } },
          y: { beginAtZero: true, max: opts.max, grid: { color: grid }, ticks: { color: text } },
        },
        plugins: {
          legend: { labels: { color: text, boxWidth: 12, boxHeight: 2 } },
          tooltip: { callbacks: { title: (items) => (items.length ? fmtTime(items[0].parsed.x) : '') } },
        },
      },
    });
  }

  /// 全部の点を入れ直す（points[i] が i 本目の線の点）。withDate なら目盛りに日付も出す
  set(points, withDate = false) {
    this.withDate = withDate;
    this.chart.data.datasets.forEach((d, i) => { d.data = points[i] || []; });
    this.chart.update('none');
  }

  /// 1つの時刻の値を足し、keepMs より古い点を捨てる（1時間の表示を毎秒の値で伸ばす）
  append(x, ys, keepMs) {
    for (let i = 0; i < this.chart.data.datasets.length; ++i) {
      const data = this.chart.data.datasets[i].data;
      data.push({ x, y: ys[i] });
      while (data.length && data[0].x < x - keepMs) data.shift();
    }
    this.chart.update('none');
  }

  destroy() { this.chart.destroy(); }
}

/// 棒のグラフ（分かれ方・前と後の比べ）。横は名前の並び（M3）
export class BarChart {
  /**
   * @param canvas 描く canvas
   * @param labels 横の名前の並び
   * @param series [{ label }]（棒の組ごと）
   * @param opts   { unit }（縦の軸の値の後ろに付ける字）
   */
  constructor(canvas, labels, series, opts = {}) {
    const text = css('--muted'), grid = css('--line');
    const unit = opts.unit || '';
    this.chart = new Chart(canvas, {
      type: 'bar',
      data: {
        labels,
        datasets: series.map((s, i) => {
          const color = css(PALETTE[i % PALETTE.length]);
          return { label: s.label, data: [], backgroundColor: color, borderColor: color };
        }),
      },
      options: {
        animation: false, responsive: true, maintainAspectRatio: false,
        scales: {
          x: { grid: { display: false }, ticks: { color: text } },
          y: { beginAtZero: true, grid: { color: grid }, ticks: { color: text, callback: (v) => v + unit } },
        },
        plugins: {
          legend: { labels: { color: text, boxWidth: 12 } },
          tooltip: { callbacks: { label: (item) => `${item.dataset.label}: ${Math.round(item.parsed.y * 10) / 10}${unit}` } },
        },
      },
    });
  }

  /// 値を入れ直す（values[i] が i 組目の棒の並び）
  set(values) {
    this.chart.data.datasets.forEach((d, i) => { d.data = values[i] || []; });
    this.chart.update('none');
  }

  destroy() { this.chart.destroy(); }
}