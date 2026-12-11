// The computer for the Bluetooth chapter: a plain laptop (aluminium base and lid, black bezel, a dark keyboard well
// and a trackpad) behind the device, its screen showing the device in a Bluetooth list that says "Connected" when the
// device's own screen does. Generic on purpose: no logo, no notch, no particular system's look.
//
// Built at a 13-inch laptop's size in millimetres, origin at the middle of the base's underside, +z towards the person
// typing; the stage scales and places it. Every material is transparent so the whole laptop can fade in and out
// (setPresence); render orders keep its parts in a fixed order, back to front.
import {
	CanvasTexture,
	Group,
	LinearMipmapLinearFilter,
	Mesh,
	MeshBasicMaterial,
	MeshStandardMaterial,
	Object3D,
	SRGBColorSpace,
	type Material,
	type Texture
} from 'three';
import { Builder, arc, roundedRect, roundedRectPlane } from './geometry.ts';

const BASE = { w: 304, d: 212, t: 11, r: 16 } as const;
/** The lid, and how far it leans back from upright, degrees. */
const LID = { h: 206, t: 5, r: 13, lean: 17 } as const;
/** The display inside the black bezel: its margins on the lid, and its corner radius. */
const DISPLAY = { side: 9, top: 9, bottom: 14, r: 5 } as const;
const DISPLAY_W = BASE.w - 2 * DISPLAY.side;
const DISPLAY_H = LID.h - DISPLAY.top - DISPLAY.bottom;
/** The deck: the keyboard well, back from the hinge, and the trackpad, in from the front edge. */
const KEYS = { w: 266, d: 104, back: 16 } as const;
const PAD = { w: 136, d: 80, front: 9, r: 7 } as const;

/** The device's own emerald, and the deep one for text on a light ground (styles/tokens.css). */
const MINT = '#3ddc97';
const ACCENT_INK = '#0a7d4f';
const FONT = '"Inter Variable", system-ui, -apple-system, "Segoe UI", Roboto, sans-serif';

/** What the laptop's Bluetooth window says about the device. */
export type LinkStatus = 'off' | 'ready' | 'connected';

export interface Laptop {
	/** Place, turn and scale this. */
	group: Group;
	/** The middle of the display, for aiming the Bluetooth rings at. */
	screenCentre: Object3D;
	/** 0..1: fades the whole laptop; hidden at 0. */
	setPresence(presence: number): void;
	/** Redraws the screen when the status changes. */
	setStatus(status: LinkStatus): void;
	/** Its textures (the scene's traversal disposes the geometry and materials). */
	dispose(): void;
}

export function buildLaptop(maxAnisotropy: number): Laptop {
	const group = new Group();
	group.name = 'laptop';
	group.visible = false;

	// ---- Materials. Satin aluminium, lit mostly by the studio (environment.ts): a pure metal would mirror its dark
	// front. The trackpad is the same metal a shade darker, so it shows on the deck.
	const aluminium = new MeshStandardMaterial({
		color: 0xd9dbde,
		roughness: 0.42,
		metalness: 0.28,
		envMapIntensity: 1.4
	});
	const bezel = new MeshStandardMaterial({ color: 0x09090b, roughness: 0.12, metalness: 0 });
	const keysTexture = canvasTexture(drawKeyboard(), maxAnisotropy);
	const keyboard = new MeshStandardMaterial({ map: keysTexture, roughness: 0.7, metalness: 0 });
	const trackpad = new MeshStandardMaterial({
		color: 0xb9bbbf,
		roughness: 0.3,
		metalness: 0.3,
		envMapIntensity: 1.4
	});
	const [screenCanvas, screenContext] = makeCanvas(1024, Math.round((1024 * DISPLAY_H) / DISPLAY_W));
	const screenTexture = canvasTexture(screenCanvas, maxAnisotropy);
	const display = new MeshBasicMaterial({ map: screenTexture, toneMapped: false });
	const shadowTexture = new CanvasTexture(drawShadow());
	const shadow = new MeshBasicMaterial({ color: 0x000000, map: shadowTexture, depthWrite: false, toneMapped: false });
	const SHADOW_OPACITY = 0.3;

	/** Each material and its opacity when fully present. */
	const fades: [Material, number][] = [
		[aluminium, 1],
		[bezel, 1],
		[keyboard, 1],
		[trackpad, 1],
		[display, 1],
		[shadow, SHADOW_OPACITY]
	];
	for (const [m] of fades) m.transparent = true;

	const add = (parent: Object3D, mesh: Mesh, order: number): Mesh => {
		mesh.renderOrder = order;
		parent.add(mesh);
		return mesh;
	};

	// ---- The base: its outline swept up its side, softly rounded top and bottom, then stood on the floor (y up).
	const baseOutline = roundedRect(BASE.w, BASE.d, BASE.r, 10);
	const baseGeo = new Builder()
		.sweep(baseOutline, [
			...arc(-1.5, 1.5, 1.5, 1.5, -Math.PI / 2, 0, 3),
			...arc(-2, BASE.t - 2, 2, 2, 0, Math.PI / 2, 4)
		])
		.cap(baseOutline, -1.5, 0, -1)
		.cap(baseOutline, -2, BASE.t, 1)
		.build()
		.rotateX(-Math.PI / 2);
	add(group, new Mesh(baseGeo, aluminium), -5);

	// The soft shadow it sits on.
	const shadowMesh = add(group, new Mesh(roundedRectPlane(BASE.w * 1.3, BASE.d * 1.5, 1, 1), shadow), -6);
	shadowMesh.rotation.x = -Math.PI / 2;
	shadowMesh.position.set(0, 0.3, -BASE.d * 0.08);

	// The deck: the keyboard well and the trackpad, just above the aluminium.
	const well = add(group, new Mesh(roundedRectPlane(KEYS.w, KEYS.d, 4, 4), keyboard), -4);
	well.rotation.x = -Math.PI / 2;
	well.position.set(0, BASE.t + 0.15, -BASE.d / 2 + KEYS.back + KEYS.d / 2);
	const pad = add(group, new Mesh(roundedRectPlane(PAD.w, PAD.d, PAD.r, 6), trackpad), -4);
	pad.rotation.x = -Math.PI / 2;
	pad.position.set(0, BASE.t + 0.15, BASE.d / 2 - PAD.front - PAD.d / 2);

	// ---- The lid, hinged at the back of the deck and leaning back. Built facing +z, its bottom edge on the hinge.
	const lid = new Group();
	lid.position.set(0, BASE.t, -BASE.d / 2 + 5);
	lid.rotation.x = (-LID.lean * Math.PI) / 180;
	group.add(lid);
	const lidOutline = roundedRect(BASE.w, LID.h, LID.r, 10);
	const lidGeo = new Builder()
		.sweep(lidOutline, [
			...arc(-1.2, -LID.t + 1.2, 1.2, 1.2, -Math.PI / 2, 0, 3),
			...arc(-1.2, -1.2, 1.2, 1.2, 0, Math.PI / 2, 3)
		])
		.cap(lidOutline, -1.2, -LID.t, -1)
		.cap(lidOutline, -1.2, 0, 1)
		.build()
		.translate(0, LID.h / 2, 0);
	add(lid, new Mesh(lidGeo, aluminium), -5);
	// Black glass nearly to the lid's edge, and the display in it.
	const glass = add(lid, new Mesh(roundedRectPlane(BASE.w - 4, LID.h - 4, LID.r - 2, 8), bezel), -4);
	glass.position.set(0, LID.h / 2, 0.2);
	const screen = add(lid, new Mesh(roundedRectPlane(DISPLAY_W, DISPLAY_H, DISPLAY.r, 6), display), -3);
	screen.position.set(0, DISPLAY.bottom + DISPLAY_H / 2, 0.4);
	const screenCentre = new Object3D();
	screen.add(screenCentre);

	// ---- The screen: a Bluetooth window listing the device.
	let status: LinkStatus = 'off';
	let disposed = false;
	const redraw = (): void => {
		drawScreen(screenContext, screenCanvas.width, screenCanvas.height, status);
		screenTexture.needsUpdate = true;
	};
	redraw();
	// Drawn at once with whatever face there is, then again once Inter is in (the page loads it anyway).
	document.fonts?.load(`600 40px ${FONT}`).then(
		() => !disposed && redraw(),
		() => undefined
	);

	return {
		group,
		screenCentre,
		setPresence(presence: number) {
			group.visible = presence > 0.002;
			for (const [m, full] of fades) m.opacity = full * presence;
		},
		setStatus(next: LinkStatus) {
			if (next === status) return;
			status = next;
			redraw();
		},
		dispose() {
			disposed = true;
			for (const t of [keysTexture, screenTexture, shadowTexture] satisfies Texture[]) t.dispose();
		}
	};
}

function makeCanvas(w: number, h: number): [HTMLCanvasElement, CanvasRenderingContext2D] {
	const c = document.createElement('canvas');
	c.width = w;
	c.height = h;
	const g = c.getContext('2d');
	if (!g) throw new Error('laptop: no 2D canvas');
	return [c, g];
}

function canvasTexture(canvas: HTMLCanvasElement, maxAnisotropy: number): CanvasTexture {
	const t = new CanvasTexture(canvas);
	t.colorSpace = SRGBColorSpace;
	t.minFilter = LinearMipmapLinearFilter;
	t.anisotropy = Math.min(8, maxAnisotropy); // the deck is seen at a grazing angle
	return t;
}

function roundRect(g: CanvasRenderingContext2D, x: number, y: number, w: number, h: number, r: number): void {
	g.beginPath();
	g.roundRect(x, y, w, h, r);
}

/** The keyboard well: dark keys on a darker ground, a laptop's rows (a short function row, then five). */
function drawKeyboard(): HTMLCanvasElement {
	const W = 1024;
	const H = Math.round((W * KEYS.d) / KEYS.w);
	const [c, g] = makeCanvas(W, H);
	g.fillStyle = '#141517';
	g.fillRect(0, 0, W, H);
	const margin = 14;
	const gap = 7;
	const unit = (W - 2 * margin) / 15;
	// Widths in key units, each row 15 across; the bottom row ends in the arrow keys' three units.
	const rows: [height: number, widths: number[]][] = [
		[0.6, Array(15).fill(1)],
		[1, [...Array(13).fill(1), 2]],
		[1, [1.5, ...Array(12).fill(1), 1.5]],
		[1, [1.75, ...Array(11).fill(1), 2.25]],
		[1, [2.25, ...Array(10).fill(1), 2.75]],
		[1, [1, 1, 1, 1.25, 5.5, 1.25, 1, 3]]
	];
	const rowUnit = (H - 2 * margin) / rows.reduce((sum, [h]) => sum + h, 0);
	g.fillStyle = '#2b2c30';
	let y = margin;
	rows.forEach(([h, widths], r) => {
		const rh = h * rowUnit;
		let x = margin;
		widths.forEach((w, k) => {
			const kw = w * unit;
			const arrows = r === rows.length - 1 && k === widths.length - 1;
			if (arrows) {
				// An inverted T: up above, then left, down, right, each half a row tall.
				const a = kw / 3;
				const half = (rh - gap) / 2;
				roundRect(g, x + a + gap / 2, y + gap / 2, a - gap, half - gap / 2, 5);
				g.fill();
				for (let i = 0; i < 3; i++) {
					roundRect(g, x + i * a + gap / 2, y + gap / 2 + half + gap / 2, a - gap, half - gap / 2, 5);
					g.fill();
				}
			} else {
				roundRect(g, x + gap / 2, y + gap / 2, kw - gap, rh - gap, 7);
				g.fill();
			}
			x += kw;
		});
		y += rh;
	});
	return c;
}

/** A soft shadow under the base: its footprint, blurred, as alpha. */
function drawShadow(): HTMLCanvasElement {
	const [c, g] = makeCanvas(256, 256);
	// Drawn off the canvas so only its blurred shadow lands on it (canvas `filter` is not everywhere).
	const off = 1000;
	g.shadowColor = 'rgba(0, 0, 0, 1)';
	g.shadowBlur = 22;
	g.shadowOffsetX = off;
	g.fillStyle = '#000';
	// The base fills 1/1.3 of the plane's width and 1/1.5 of its depth (the plane is a little longer behind).
	const w = 256 / 1.3;
	const h = 256 / 1.5;
	roundRect(g, (256 - w) / 2 - off, (256 - h) / 2 + 256 * 0.05, w, h, 14);
	g.fill();
	// The material is black; the texture carries the alpha.
	g.globalCompositeOperation = 'source-in';
	g.shadowColor = 'transparent';
	g.fillStyle = '#fff';
	g.fillRect(0, 0, 256, 256);
	return c;
}

/** The laptop's screen: a quiet light desktop and a small Bluetooth window with the device in it. */
function drawScreen(g: CanvasRenderingContext2D, W: number, H: number, status: LinkStatus): void {
	const wall = g.createLinearGradient(0, 0, W, H);
	wall.addColorStop(0, '#eef0ec');
	wall.addColorStop(1, '#d5ddd8');
	g.fillStyle = wall;
	g.fillRect(0, 0, W, H);
	const glow = g.createRadialGradient(W * 0.15, H * 1.05, 0, W * 0.15, H * 1.05, W * 0.75);
	glow.addColorStop(0, 'rgba(61, 220, 151, 0.22)');
	glow.addColorStop(1, 'rgba(61, 220, 151, 0)');
	g.fillStyle = glow;
	g.fillRect(0, 0, W, H);

	// The window, towards the right: the device floats in front of the laptop's left side.
	const ww = 600;
	const wh = 300;
	const wx = Math.round(W * 0.6 - ww / 2);
	const wy = Math.round((H - wh) / 2) - 14;
	g.save();
	g.shadowColor = 'rgba(20, 30, 25, 0.18)';
	g.shadowBlur = 44;
	g.shadowOffsetY = 16;
	g.fillStyle = '#fcfcfb';
	roundRect(g, wx, wy, ww, wh, 22);
	g.fill();
	g.restore();

	const pad = 36;
	// Title and the switch, which is on.
	g.fillStyle = '#141413';
	g.font = `650 40px ${FONT}`;
	g.textBaseline = 'middle';
	g.fillText('Bluetooth', wx + pad, wy + 52);
	const sw = 78;
	const sh = 44;
	const sx = wx + ww - pad - sw;
	const sy = wy + 52 - sh / 2;
	g.fillStyle = MINT;
	roundRect(g, sx, sy, sw, sh, sh / 2);
	g.fill();
	g.fillStyle = '#ffffff';
	g.beginPath();
	g.arc(sx + sw - sh / 2, sy + sh / 2, sh / 2 - 5, 0, Math.PI * 2);
	g.fill();
	g.fillStyle = '#e4e5e1';
	g.fillRect(wx, wy + 100, ww, 2);

	// The device's row: a keyboard icon, its name, and how it is.
	const ry = wy + 128;
	const icon = 104;
	g.fillStyle = '#eceeeb';
	roundRect(g, wx + pad, ry, icon, icon, 24);
	g.fill();
	const kx = wx + pad + 18;
	const ky = ry + 30;
	const kw = icon - 36;
	const kh = icon - 60;
	g.strokeStyle = '#3a3b38';
	g.lineWidth = 5;
	roundRect(g, kx, ky, kw, kh, 7);
	g.stroke();
	g.fillStyle = '#3a3b38';
	for (let row = 0; row < 2; row++) {
		for (let k = 0; k < 4; k++) g.fillRect(kx + 10 + k * 13, ky + 9 + row * 10, 6, 5);
	}
	g.fillRect(kx + 18, ky + kh - 11, kw - 36, 5);

	const tx = wx + pad + icon + 28;
	g.fillStyle = '#141413';
	g.font = `600 40px ${FONT}`;
	// The Bluetooth name: "VocaKey-" and four characters of the board's MAC (core/devname.h). This one is demo
	// mode's (main/ui/ui_debug.h), so it agrees with a capture of the device's own Bluetooth screen.
	g.fillText('VocaKey-5E1A', tx, ry + 32);
	const label = status === 'connected' ? 'Connected' : status === 'ready' ? 'Ready to pair' : 'Not connected';
	const dotY = ry + 80;
	g.beginPath();
	g.arc(tx + 10, dotY, 10, 0, Math.PI * 2);
	if (status === 'connected') {
		g.fillStyle = MINT;
		g.fill();
	} else {
		g.strokeStyle = '#a6a7a1';
		g.lineWidth = 4;
		g.beginPath();
		g.arc(tx + 10, dotY, 8, 0, Math.PI * 2);
		g.stroke();
	}
	g.fillStyle = status === 'connected' ? ACCENT_INK : '#6f706a';
	g.font = `500 32px ${FONT}`;
	g.fillText(label, tx + 32, dotY + 1);
}
