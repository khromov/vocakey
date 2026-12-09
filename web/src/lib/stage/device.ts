// The Waveshare ESP32-S3-Touch-AMOLED-1.8, built from its drawing. Millimetres; origin at the centre of the case;
// +x is the right edge seen from the front (BOOT, USB-C, PWR), +y up, +z out of the screen.
import {
	AdditiveBlending,
	AlwaysDepth,
	AlwaysStencilFunc,
	BackSide,
	BoxGeometry,
	CylinderGeometry,
	EqualStencilFunc,
	Group,
	KeepStencilOp,
	Mesh,
	MeshBasicMaterial,
	MeshPhysicalMaterial,
	MeshStandardMaterial,
	Object3D,
	ReplaceStencilOp,
	type BufferGeometry,
	type Material,
	type Texture,
	Vector2
} from 'three';
import { RoundedBoxGeometry } from 'three/addons/geometries/RoundedBoxGeometry.js';
import { Builder, arc, roundedRect, roundedRectPlane, tube, type ProfilePoint } from './geometry.ts';

/** The device's own emerald (main/ui/ui.cpp, --device-mint). */
const MINT = 0x3ddc97;

/** The case, from Waveshare's drawing. */
export const CASE = { w: 37.6, h: 45.2, d: 15, r: 8.5 } as const;
/** The display's active area (368 × 448 px), centred on the face. */
export const DISPLAY = { w: 28.7, h: 34.94, r: 3.43 } as const;

const FRONT = CASE.d / 2;
const BACK = -CASE.d / 2;
/** The front fillet is wide and tall; the back one small (the back cover is nearly flat). */
const FILLET_FRONT_O = 1.9;
const FILLET_FRONT_Z = 2.6;
const FILLET_BACK = 1.3;
/** The rounded lip where the bezel turns down into the glass's well. */
const LIP = 0.3;
/** The glass sits in the bezel, a little below its crest. */
const GLASS_INSET = FILLET_FRONT_O + LIP + 0.05;
const GLASS_TOP = FRONT - 0.22;
const GLASS_EDGE = 0.45;
const WELL_FLOOR = FRONT - 1.1;
/** The back cover's seam on the side wall, 3.6 mm in from the back. */
const SEAM = BACK + 3.6;

/** Right-edge features, centred on the thickness; y from the drawing (29 %, 51 % and 73 % down from the top). */
const EDGE_Z = 0;
const BOOT_Y = CASE.h / 2 - 0.29 * CASE.h;
const USB_Y = CASE.h / 2 - 0.51 * CASE.h;
const PWR_Y = CASE.h / 2 - 0.73 * CASE.h;
/** How far a button stands proud of the wall, and how far BOOT goes in when pressed. */
const BUTTON_PROUD = 0.75;
const BUTTON_TRAVEL = 0.6;

export interface Device {
	/** The whole device. Pose it by rotating this. */
	root: Group;
	/** The display, unlit, showing `screenTexture`. */
	screen: Mesh;
	/**
	 * At the mouth of the USB-C port, its +z pointing out of the port: the cable is parented here and slides along z.
	 * Give what hangs here renderOrder PORT_ORDER.cable, so it draws after the port's interior and a plug can be seen
	 * going into it.
	 */
	port: Object3D;
	/** The meshes that cast the contact shadow. */
	casters: Mesh[];
	/** On the BOOT key's face, its +z pointing out of the wall: the halo (halo.ts) hangs here. */
	bootAnchor: Object3D;
	/** 0 = BOOT at rest, 1 = pressed in. */
	setBoot(press: number): void;
	/** 0..1: BOOT and the gap round it light up in the device's emerald (the talk chapter's cue). */
	setBootGlow(glow: number): void;
	/**
	 * The streak in the glass: `at` slides it diagonally across (0 = top-left corner, 1 = bottom-right), `strength` is
	 * its brightness (linear; a few hundredths is plenty).
	 */
	setStreak(at: number, strength: number): void;
	/** A new reflection map for the glass: the stage bakes the scene's again when a lost context comes back. */
	setEnvironment(environment: Texture): void;
}

/** Render order inside the port: the stencil mask, then its interior from the back forwards, then the cable. */
export const PORT_ORDER = { mask: 2, interior: 3, cable: 10 } as const;

/**
 * `environment` is the scene's reflection map: the glass's reflection layer takes it directly, because a material's
 * envMapIntensity only applies to its own envMap, not to scene.environment.
 */
export function buildDevice(screenTexture: Texture, environment: Texture): Device {
	const root = new Group();
	root.name = 'device';
	const casters: Mesh[] = [];

	// ---- Materials
	const plastic = new MeshPhysicalMaterial({
		color: 0x121214,
		roughness: 0.5,
		metalness: 0,
		clearcoat: 0.3,
		clearcoatRoughness: 0.45
	});
	const buttonPlastic = new MeshPhysicalMaterial({
		color: 0x161618,
		roughness: 0.38,
		metalness: 0,
		clearcoat: 0.4,
		clearcoatRoughness: 0.3
	});
	// Black glass. Its top is a black, unlit cap with the screen on it; one reflective layer over the whole top (added,
	// so its black base contributes nothing but reflections) then gives the glass and the screen the same reflections.
	const glassEdge = new MeshStandardMaterial({ color: 0x020203, roughness: 0.05, metalness: 0 });
	const glassTop = new MeshBasicMaterial({ color: 0x010101 });
	const glassReflection = new MeshStandardMaterial({
		color: 0x000000,
		roughness: 0.05,
		metalness: 0,
		// Toned down from physical: facing a soft box, real glass would bleach the screen, and the screen is the point.
		envMap: environment,
		envMapIntensity: 0.3,
		transparent: true,
		depthWrite: false,
		blending: AdditiveBlending
	});
	// A soft diagonal streak of light in the glass, sliding across as the device turns (stage: setStreak). The studio's
	// reflections alone leave a flat glass uniformly black from most angles.
	const streak = { value: new Vector2(0.5, 0) };
	glassReflection.onBeforeCompile = (shader) => {
		shader.uniforms.uStreak = streak;
		shader.vertexShader = shader.vertexShader
			.replace('#include <common>', '#include <common>\nvarying vec2 vStreakUv;')
			.replace('#include <uv_vertex>', '#include <uv_vertex>\nvStreakUv = uv;');
		shader.fragmentShader = shader.fragmentShader
			.replace('#include <common>', '#include <common>\nvarying vec2 vStreakUv;\nuniform vec2 uStreak;')
			.replace(
				'#include <opaque_fragment>',
				`float streakT = (1.0 - vStreakUv.y) * 0.56 + vStreakUv.x * 0.44 - uStreak.x;
				float streakA = smoothstep(-0.26, 0.0, streakT) * (1.0 - smoothstep(0.0, 0.2, streakT));
				outgoingLight += vec3(uStreak.y * streakA);
				#include <opaque_fragment>`
			);
	};
	const hole = new MeshStandardMaterial({ color: 0x050506, roughness: 0.9 });
	// BOOT's own key and slot, so they can glow without lighting PWR: the key in the emerald, the gap round it a little
	// brighter, as if lit from inside.
	const bootKey = buttonPlastic.clone();
	bootKey.emissive.set(MINT);
	bootKey.emissiveIntensity = 0;
	const bootSlot = hole.clone();
	bootSlot.emissive.set(MINT);
	bootSlot.emissiveIntensity = 0;
	const screwMetal = new MeshStandardMaterial({ color: 0x2c2c30, roughness: 0.35, metalness: 0.9 });

	// ---- Case: the outline swept along its side profile, the well under the glass, and the back.
	const outline = roundedRect(CASE.w, CASE.h, CASE.r, 16);
	const profile: ProfilePoint[] = [
		...arc(-FILLET_BACK, BACK + FILLET_BACK, FILLET_BACK, FILLET_BACK, -Math.PI / 2, 0, 6),
		// The back cover's seam: a hairline step into the wall and out again.
		{ o: 0, z: SEAM - 0.1, no: 1, nz: 0 },
		{ o: 0, z: SEAM - 0.1, no: 0, nz: 1 },
		{ o: -0.16, z: SEAM - 0.1, no: 0, nz: 1 },
		{ o: -0.16, z: SEAM - 0.1, no: 1, nz: 0 },
		{ o: -0.16, z: SEAM + 0.1, no: 1, nz: 0 },
		{ o: -0.16, z: SEAM + 0.1, no: 0, nz: -1 },
		{ o: 0, z: SEAM + 0.1, no: 0, nz: -1 },
		{ o: 0, z: SEAM + 0.1, no: 1, nz: 0 },
		...arc(-FILLET_FRONT_O, FRONT - FILLET_FRONT_Z, FILLET_FRONT_O, FILLET_FRONT_Z, 0, Math.PI / 2, 14),
		...arc(-FILLET_FRONT_O, FRONT - LIP, LIP, LIP, Math.PI / 2, Math.PI, 5).slice(1),
		{ o: -FILLET_FRONT_O - LIP, z: WELL_FLOOR, no: -1, nz: 0 },
		{ o: -FILLET_FRONT_O - LIP, z: WELL_FLOOR, no: 0, nz: 1 }
	];
	const caseGeo = new Builder()
		.sweep(outline, profile)
		.cap(outline, -FILLET_FRONT_O - LIP, WELL_FLOOR, 1)
		.cap(outline, -FILLET_BACK, BACK, -1)
		.build();
	const caseMesh = new Mesh(caseGeo, plastic);
	caseMesh.name = 'case';
	root.add(caseMesh);
	casters.push(caseMesh);

	// ---- Glass: a slab in the well with a rounded top edge that catches the light.
	const glassOutline = roundedRect(CASE.w - 2 * GLASS_INSET, CASE.h - 2 * GLASS_INSET, CASE.r - GLASS_INSET, 16);
	const glassEdgeGeo = new Builder()
		.sweep(glassOutline, [
			{ o: 0, z: WELL_FLOOR, no: 1, nz: 0 },
			...arc(-GLASS_EDGE, GLASS_TOP - GLASS_EDGE, GLASS_EDGE, GLASS_EDGE, 0, Math.PI / 2, 6)
		])
		.build();
	root.add(new Mesh(glassEdgeGeo, glassEdge));
	const glassTopGeo = new Builder().cap(glassOutline, -GLASS_EDGE, 0, 1).build();
	const top = new Mesh(glassTopGeo, glassTop);
	top.position.z = GLASS_TOP;
	root.add(top);

	// ---- Screen: on the glass (the gap under real glass is too thin to see), then the glass's reflection over both.
	const screenGeo = roundedRectPlane(DISPLAY.w, DISPLAY.h, DISPLAY.r, 10);
	const screen = new Mesh(screenGeo, new MeshBasicMaterial({ map: screenTexture, toneMapped: false }));
	screen.name = 'screen';
	screen.position.z = GLASS_TOP + 0.02;
	root.add(screen);
	const reflection = new Mesh(glassTopGeo, glassReflection);
	reflection.position.z = GLASS_TOP + 0.04;
	reflection.renderOrder = 1;
	root.add(reflection);

	// ---- Right edge. Things on the wall are built facing +z and turned so that +z points along +x.
	const onRightWall = (o: Object3D, y: number, out = 0): Object3D => {
		o.rotation.y = Math.PI / 2;
		o.position.set(CASE.w / 2 + out, y, EDGE_Z);
		root.add(o);
		return o;
	};

	// Buttons: a rounded key standing out of a dark slot. Built with x = proud direction, so no turning.
	const keyGeo = new RoundedBoxGeometry(2, 4, 2.5, 4, 0.6);
	const slotGeo = roundedRectPlane(2.9, 4.7, 0.9, 6);
	const keys: Mesh[] = [];
	for (const [y, keyMat, slotMat] of [
		[BOOT_Y, bootKey, bootSlot],
		[PWR_Y, buttonPlastic, hole]
	] as const) {
		onRightWall(new Mesh(slotGeo, slotMat), y, 0.02);
		const key = new Mesh(keyGeo, keyMat);
		key.position.set(CASE.w / 2 + BUTTON_PROUD - 1, y, EDGE_Z);
		root.add(key);
		casters.push(key);
		keys.push(key);
	}
	const boot = keys[0];
	const bootRest = boot.position.x;
	const bootAnchor = onRightWall(new Object3D(), BOOT_Y, BUTTON_PROUD);
	bootAnchor.name = 'boot-anchor';

	// ---- Left edge, from the drawing's side view (mm down from the top, z from the centre of the thickness): the
	// speaker hole, a vent slot, the microSD slot, and the microphone's pinhole. Dark shapes on the wall; the speaker
	// hole is up where the wall starts to round into the corner, so each one is set on the wall's actual curve.
	const LEFT_OPENINGS: [w: number, h: number, down: number, z: number][] = [
		[2.4, 2.4, 6.3, -0.3],
		[1.0, 8.5, 14.3, 2.4],
		[2.7, 13.5, 28.9, 2.4],
		[0.8, 0.8, 35.7, -0.8]
	];
	const straight = CASE.h / 2 - CASE.r;
	for (const [w, h, down, z] of LEFT_OPENINGS) {
		const y = CASE.h / 2 - down;
		const a = Math.asin(Math.min(1, Math.max(0, Math.abs(y) - straight) / CASE.r)) * Math.sign(y);
		const nx = -Math.cos(a);
		const ny = Math.sin(a);
		const x = -(CASE.w / 2 - CASE.r) + CASE.r * nx;
		const m = new Mesh(roundedRectPlane(w, h, Math.min(w, h) / 2, 8), hole);
		m.position.set(x + nx * 0.02, y + ny * 0.02, z);
		m.lookAt(x + nx, y + ny, z); // +z (the shape's face) along the wall's normal
		root.add(m);
	}

	// USB-C port. The case cannot have a hole cut in it, so the port is drawn through a stencil: a mask on the wall marks
	// the opening, and the interior (drawn after the case, ignoring depth, only where the mask is) shows through it.
	// Inside, from the front: the case's own opening, the receptacle's metal shell, and the tongue in the middle.
	const OPEN_W = 3.4; // across the thickness
	const OPEN_H = 9.0; // along the edge
	const SHELL = 0.38; // the shell's lip, seen face-on
	const PLASTIC_DEPTH = 0.9;
	const DEPTH = 4.2;
	const opening = roundedRect(OPEN_W, OPEN_H, OPEN_W / 2, 10);
	const inner = roundedRect(OPEN_W - 2 * SHELL, OPEN_H - 2 * SHELL, OPEN_W / 2 - SHELL, 10);

	const maskMat = new MeshBasicMaterial({
		colorWrite: false,
		depthWrite: false,
		stencilWrite: true,
		stencilRef: 1,
		stencilFunc: AlwaysStencilFunc,
		stencilZPass: ReplaceStencilOp
	});
	const throughMask = <M extends Material>(m: M): M => {
		m.stencilWrite = true; // turns the stencil test on; the ops keep the buffer as it is
		m.stencilRef = 1;
		m.stencilFunc = EqualStencilFunc;
		m.stencilFail = m.stencilZFail = m.stencilZPass = KeepStencilOp;
		m.depthFunc = AlwaysDepth;
		return m;
	};
	const portDark = throughMask(new MeshStandardMaterial({ color: 0x030304, roughness: 0.8 }));
	const portWall = throughMask(new MeshStandardMaterial({ color: 0x0b0b0c, roughness: 0.7, side: BackSide }));
	const shellWall = throughMask(
		new MeshStandardMaterial({ color: 0x6a6a6e, roughness: 0.35, metalness: 1, side: BackSide })
	);
	const shellLip = throughMask(new MeshStandardMaterial({ color: 0xb4b4b8, roughness: 0.28, metalness: 1 }));
	const tongueMat = throughMask(new MeshStandardMaterial({ color: 0x2a2a2c, roughness: 0.35, metalness: 0.6 }));

	const port = new Group();
	port.name = 'usb-c';
	onRightWall(port, USB_Y);
	const portPart = (geo: BufferGeometry, mat: Material, z: number, order: number): Mesh => {
		const m = new Mesh(geo, mat);
		m.position.z = z;
		m.renderOrder = order;
		port.add(m);
		return m;
	};
	portPart(roundedRectPlane(OPEN_W, OPEN_H, OPEN_W / 2, 10), maskMat, 0.03, PORT_ORDER.mask);
	// Back to front, because the interior ignores depth.
	let order: number = PORT_ORDER.interior;
	portPart(new Builder().cap(inner, 0, 0, 1).build(), portDark, -DEPTH, order++);
	portPart(tube(inner, DEPTH - PLASTIC_DEPTH), shellWall, -PLASTIC_DEPTH, order++);
	const tongue = portPart(new BoxGeometry(0.7, 6.6, DEPTH - PLASTIC_DEPTH - 0.6), tongueMat, 0, order++);
	tongue.position.z = -DEPTH + (DEPTH - PLASTIC_DEPTH - 0.6) / 2;
	portPart(
		new Builder()
			.sweep(opening, [
				{ o: 0, z: 0, no: 0, nz: 1 },
				{ o: -SHELL, z: 0, no: 0, nz: 1 }
			])
			.build(),
		shellLip,
		-PLASTIC_DEPTH,
		order++
	);
	portPart(tube(opening, PLASTIC_DEPTH), portWall, 0, order++);
	const portMouth = new Object3D();
	port.add(portMouth);

	// ---- Back: four screws on a 27.6 mm square, each in a counterbore.
	const boreGeo = roundedRectPlane(3.6, 3.6, 1.8, 8);
	const headGeo = new CylinderGeometry(1.3, 1.3, 0.3, 28).rotateX(Math.PI / 2);
	const slotBarGeo = new BoxGeometry(1.5, 0.28, 0.1);
	for (const sx of [-1, 1]) {
		for (const sy of [-1, 1]) {
			const g = new Group();
			g.position.set(sx * 13.8, sy * 13.8, BACK);
			g.rotation.y = Math.PI; // face -z
			const bore = new Mesh(boreGeo, hole);
			bore.position.z = 0.02;
			g.add(bore);
			g.add(new Mesh(headGeo, screwMetal));
			for (const a of [Math.PI / 4, -Math.PI / 4]) {
				const bar = new Mesh(slotBarGeo, hole);
				bar.rotation.z = a;
				bar.position.z = 0.13;
				g.add(bar);
			}
			root.add(g);
		}
	}

	return {
		root,
		screen,
		port: portMouth,
		casters,
		bootAnchor,
		setBoot(press: number) {
			boot.position.x = bootRest - BUTTON_TRAVEL * press;
		},
		setBootGlow(glow: number) {
			bootKey.emissiveIntensity = 1.1 * glow;
			bootSlot.emissiveIntensity = 0.75 * glow;
		},
		setStreak(at: number, strength: number) {
			streak.value.set(at, strength);
		},
		setEnvironment(environment: Texture) {
			glassReflection.envMap = environment;
			glassReflection.needsUpdate = true;
		}
	};
}
