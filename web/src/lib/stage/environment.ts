// The reflections: a small photo studio (soft boxes and strip lights in a dim room over a pale floor) baked into a
// PMREM once. A black, glossy object is mostly what it reflects, so this is what draws the device's edges and the
// sweep of light across its glass as it turns. The front, where a face-on screen looks, is kept dark on purpose: the
// glass then stays black and the screen reads.
import {
	AdditiveBlending,
	BackSide,
	BoxGeometry,
	DataTexture,
	Mesh,
	MeshBasicMaterial,
	PMREMGenerator,
	PlaneGeometry,
	Scene,
	type Texture,
	type WebGLRenderer
} from 'three';

interface Panel {
	/** Direction from the device, degrees: azimuth 0 = towards the viewer, -90 = left, 90 = right, 180 = behind. */
	az: number;
	el: number;
	/** Width and height, in a room about 30 units across, at `DIST` from the centre. */
	size: [number, number];
	/** Linear brightness (1 = white paper). */
	power: number;
}

const DIST = 12;
const PANELS: Panel[] = [
	// A big soft box overhead: the top edges and the crest of the bezel.
	{ az: 10, el: 68, size: [18, 12], power: 2.6 },
	// Key strip on the left, a little in front: a long line down the left edges.
	{ az: -78, el: 12, size: [3.5, 18], power: 4.5 },
	// A wide band front-left and above the glass's usual reflection: its lower edge sweeps across the glass as the device
	// turns and tips, and leaves the screen clear when it faces the viewer.
	{ az: -45, el: 32, size: [16, 6.5], power: 1.3 },
	// Rim strip behind on the right: picks out the right edge, the buttons and the port.
	{ az: 118, el: 8, size: [3, 18], power: 5 },
	// Something for the back to catch during the intro spin.
	{ az: 190, el: 28, size: [14, 8], power: 1.4 }
];

/** A white square whose alpha falls off softly towards its edges: a soft box's diffuser. */
function diffuser(): DataTexture {
	const n = 64;
	const data = new Uint8Array(n * n * 4);
	const fall = (t: number): number => {
		const x = Math.min(Math.max((1 - Math.abs(t)) / 0.3, 0), 1);
		return x * x * (3 - 2 * x);
	};
	for (let j = 0; j < n; j++) {
		for (let i = 0; i < n; i++) {
			const a = fall(((i + 0.5) / n) * 2 - 1) * fall(((j + 0.5) / n) * 2 - 1);
			const k = (j * n + i) * 4;
			data[k] = data[k + 1] = data[k + 2] = 255;
			data[k + 3] = Math.round(a * 255);
		}
	}
	const t = new DataTexture(data, n, n);
	t.needsUpdate = true;
	return t;
}

export function studioEnvironment(renderer: WebGLRenderer): Texture {
	const scene = new Scene();
	const room = new BoxGeometry(36, 30, 36);
	const quad = new PlaneGeometry(1, 1);
	const soft = diffuser();
	const materials: MeshBasicMaterial[] = [];

	// The room: dim, so the glass stays black where no light is.
	const roomMat = new MeshBasicMaterial({ color: 0x141413, side: BackSide });
	materials.push(roomMat);
	scene.add(new Mesh(room, roomMat));
	// The paper below, lit: a pale bounce along the device's lower edges.
	const floorMat = new MeshBasicMaterial({ color: 0x8a8a86 });
	materials.push(floorMat);
	const floor = new Mesh(quad, floorMat);
	floor.scale.set(36, 36, 1);
	floor.position.y = -10;
	floor.rotation.x = -Math.PI / 2;
	scene.add(floor);

	const D = Math.PI / 180;
	for (const p of PANELS) {
		const m = new MeshBasicMaterial({
			color: 0xffffff,
			map: soft,
			transparent: true,
			blending: AdditiveBlending,
			depthWrite: false
		});
		m.color.multiplyScalar(p.power);
		materials.push(m);
		const mesh = new Mesh(quad, m);
		mesh.scale.set(p.size[0], p.size[1], 1);
		const c = Math.cos(p.el * D);
		mesh.position.set(DIST * Math.sin(p.az * D) * c, DIST * Math.sin(p.el * D), DIST * Math.cos(p.az * D) * c);
		mesh.lookAt(0, 0, 0);
		scene.add(mesh);
	}

	const pmrem = new PMREMGenerator(renderer);
	const texture = pmrem.fromScene(scene, 0.015).texture;
	pmrem.dispose();
	room.dispose();
	quad.dispose();
	soft.dispose();
	for (const m of materials) m.dispose();
	return texture;
}
