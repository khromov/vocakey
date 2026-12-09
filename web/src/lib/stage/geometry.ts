// Geometry for the procedural device: a rounded-rectangle outline swept along a side profile (the case, the glass,
// the plug), and flat rounded-rectangle caps with 0..1 UVs (the screen). Units are millimetres throughout.
import { BufferGeometry, Float32BufferAttribute } from 'three';

/** A closed rounded-rectangle outline in the XY plane, counter-clockwise, with the outward normal at every point. */
export interface Outline {
	x: Float32Array;
	y: Float32Array;
	nx: Float32Array;
	ny: Float32Array;
	count: number;
	w: number;
	h: number;
}

/**
 * `seg` segments per corner. Straight sides are implied between corners, so a side is one quad wide whatever its
 * length. Offsetting a point along its normal by `o` gives the outline grown by `o` (shrunk when negative), which
 * stays a true rounded rectangle as long as `r + o >= 0`.
 */
export function roundedRect(w: number, h: number, r: number, seg = 12): Outline {
	const count = 4 * (seg + 1);
	const x = new Float32Array(count);
	const y = new Float32Array(count);
	const nx = new Float32Array(count);
	const ny = new Float32Array(count);
	const cx = [w / 2 - r, -w / 2 + r, -w / 2 + r, w / 2 - r];
	const cy = [h / 2 - r, h / 2 - r, -h / 2 + r, -h / 2 + r];
	let k = 0;
	for (let c = 0; c < 4; c++) {
		for (let s = 0; s <= seg; s++) {
			const a = ((c + s / seg) * Math.PI) / 2;
			nx[k] = Math.cos(a);
			ny[k] = Math.sin(a);
			x[k] = cx[c] + r * nx[k];
			y[k] = cy[c] + r * ny[k];
			k++;
		}
	}
	return { x, y, nx, ny, count, w, h };
}

/**
 * One point of a side profile: `o` is the outward offset from the outline (negative is inwards), `z` the height, and
 * (`no`, `nz`) the surface normal in that same (outward, z) plane. A hard edge is two points at the same place with
 * different normals.
 */
export interface ProfilePoint {
	o: number;
	z: number;
	no: number;
	nz: number;
}

/** Points along an elliptical arc centred at (o, z), from angle a0 to a1 (radians, 0 = outwards, pi/2 = +z). */
export function arc(
	o: number,
	z: number,
	ro: number,
	rz: number,
	a0: number,
	a1: number,
	steps: number
): ProfilePoint[] {
	const out: ProfilePoint[] = [];
	for (let i = 0; i <= steps; i++) {
		const a = a0 + ((a1 - a0) * i) / steps;
		const c = Math.cos(a);
		const s = Math.sin(a);
		// The normal of an ellipse is the gradient of (o/ro)^2 + (z/rz)^2.
		const no = c / ro;
		const nz = s / rz;
		const l = Math.hypot(no, nz);
		out.push({ o: o + ro * c, z: z + rz * s, no: no / l, nz: nz / l });
	}
	return out;
}

/** Collects vertices and triangles, then hands back one indexed BufferGeometry. */
export class Builder {
	private pos: number[] = [];
	private nor: number[] = [];
	private uv: number[] = [];
	private idx: number[] = [];

	vertex(x: number, y: number, z: number, nx: number, ny: number, nz: number, u: number, v: number): number {
		this.pos.push(x, y, z);
		this.nor.push(nx, ny, nz);
		this.uv.push(u, v);
		return this.pos.length / 3 - 1;
	}

	tri(a: number, b: number, c: number): void {
		this.idx.push(a, b, c);
	}

	/**
	 * Sweeps `profile` around `outline`. The surface faces the side the profile's normals point to; walk the profile
	 * so that the normal is on the right of the direction of travel (back to front on an outer wall).
	 */
	sweep(outline: Outline, profile: ProfilePoint[]): this {
		const n = outline.count;
		const m = profile.length;
		const base = this.pos.length / 3;
		for (let i = 0; i < n; i++) {
			for (let j = 0; j < m; j++) {
				const p = profile[j];
				this.vertex(
					outline.x[i] + outline.nx[i] * p.o,
					outline.y[i] + outline.ny[i] * p.o,
					p.z,
					outline.nx[i] * p.no,
					outline.ny[i] * p.no,
					p.nz,
					i / n,
					j / (m - 1)
				);
			}
		}
		for (let i = 0; i < n; i++) {
			const i2 = (i + 1) % n;
			for (let j = 0; j < m - 1; j++) {
				const a = base + i * m + j;
				const b = base + i2 * m + j;
				const c = base + i2 * m + j + 1;
				const d = base + i * m + j + 1;
				// Two points at the same place (a hard edge) make a zero-area strip: skip it.
				if (profile[j].o === profile[j + 1].o && profile[j].z === profile[j + 1].z) continue;
				this.tri(a, b, c);
				this.tri(a, c, d);
			}
		}
		return this;
	}

	/**
	 * A flat cap filling `outline` grown by `o`, at height `z`, facing +z (`facing` 1) or -z (-1). The outline is convex,
	 * so a fan from the centre is enough. UVs run 0..1 across the outline's own width and height.
	 */
	cap(outline: Outline, o: number, z: number, facing: 1 | -1): this {
		const w = outline.w + 2 * o;
		const h = outline.h + 2 * o;
		const centre = this.vertex(0, 0, z, 0, 0, facing, 0.5, 0.5);
		const first = this.pos.length / 3;
		for (let i = 0; i < outline.count; i++) {
			const x = outline.x[i] + outline.nx[i] * o;
			const y = outline.y[i] + outline.ny[i] * o;
			this.vertex(x, y, z, 0, 0, facing, x / w + 0.5, y / h + 0.5);
		}
		for (let i = 0; i < outline.count; i++) {
			const a = first + i;
			const b = first + ((i + 1) % outline.count);
			if (facing === 1) this.tri(centre, a, b);
			else this.tri(centre, b, a);
		}
		return this;
	}

	build(): BufferGeometry {
		const g = new BufferGeometry();
		g.setAttribute('position', new Float32BufferAttribute(this.pos, 3));
		g.setAttribute('normal', new Float32BufferAttribute(this.nor, 3));
		g.setAttribute('uv', new Float32BufferAttribute(this.uv, 2));
		g.setIndex(this.idx);
		g.computeBoundingSphere();
		return g;
	}
}

/** A flat rounded rectangle facing +z with UVs 0..1 over its full width and height (the screen and its glass). */
export function roundedRectPlane(w: number, h: number, r: number, seg = 12): BufferGeometry {
	return new Builder().cap(roundedRect(w, h, r, seg), 0, 0, 1).build();
}

/** An open tube along -z (depth `depth`) around `outline`, normals outwards: rendered BackSide it is a hole's walls. */
export function tube(outline: Outline, depth: number): BufferGeometry {
	return new Builder()
		.sweep(outline, [
			{ o: 0, z: -depth, no: 1, nz: 0 },
			{ o: 0, z: 0, no: 1, nz: 0 }
		])
		.build();
}
