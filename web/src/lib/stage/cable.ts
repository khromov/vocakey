// A USB-C cable: the metal plug, a light-grey overmold and strain relief, and the cable curving away out of frame.
// Built along +z (out of the port), the plug's long side along y, so it can hang off the device's port anchor as is.
import {
	CatmullRomCurve3,
	CylinderGeometry,
	Group,
	Mesh,
	MeshPhysicalMaterial,
	MeshStandardMaterial,
	TubeGeometry,
	Vector3
} from 'three';
import { Builder, arc, roundedRect } from './geometry.ts';
import { PORT_ORDER } from './device.ts';

/** The receptacle's plug, per the USB-C spec: 8.25 × 2.4 mm, 6.6 mm long. */
const PLUG = { w: 2.4, h: 8.25, len: 6.6 } as const;
const BODY = { w: 5.2, h: 10.8, r: 2.3, len: 16.5, edge: 1.1 } as const;
const RELIEF = { len: 7, r0: 2.3, r1: 1.75 } as const;
const CABLE_R = 1.6;

export interface Cable {
	group: Group;
	meshes: Mesh[];
	/**
	 * How far the plug is out of the port, in millimetres along its axis (0 = seated). The group hides itself when it
	 * is far enough out to be out of frame.
	 */
	setOut(mm: number): void;
}

export function buildCable(): Cable {
	const group = new Group();
	group.name = 'cable';
	// Satin nickel. Not fully metallic: the studio is dark in front (to keep the glass black), and a pure metal facing
	// the viewer would reflect only that darkness.
	const metal = new MeshStandardMaterial({ color: 0xc8c8cc, roughness: 0.3, metalness: 0.65 });
	const plugInside = new MeshStandardMaterial({ color: 0x18181a, roughness: 0.6 });
	const overmold = new MeshPhysicalMaterial({
		color: 0xdcdcd8,
		roughness: 0.55,
		clearcoat: 0.2,
		clearcoatRoughness: 0.5
	});
	const meshes: Mesh[] = [];
	const add = (m: Mesh): Mesh => {
		m.renderOrder = PORT_ORDER.cable;
		meshes.push(m);
		group.add(m);
		return m;
	};

	// The metal shell, slightly chamfered at the tip, with its dark opening.
	const shellOutline = roundedRect(PLUG.w, PLUG.h, PLUG.w / 2, 10);
	add(
		new Mesh(
			new Builder()
				.sweep(shellOutline, [
					{ o: -0.25, z: -PLUG.len, no: 0, nz: -1 },
					...arc(-0.25, -PLUG.len + 0.25, 0.25, 0.25, -Math.PI / 2, 0, 3),
					{ o: 0, z: 0, no: 1, nz: 0 }
				])
				.build(),
			metal
		)
	);
	add(new Mesh(new Builder().cap(shellOutline, -0.25, -PLUG.len, -1).build(), plugInside));

	// The overmold: a rounded block, its edges softened front and back.
	const bodyOutline = roundedRect(BODY.w, BODY.h, BODY.r, 12);
	const e = BODY.edge;
	add(
		new Mesh(
			new Builder()
				.sweep(bodyOutline, [
					...arc(-e, e, e, e, -Math.PI / 2, 0, 6),
					...arc(-e, BODY.len - e, e, e, 0, Math.PI / 2, 6)
				])
				.cap(bodyOutline, -e, 0, -1)
				.cap(bodyOutline, -e, BODY.len, 1)
				.build(),
			overmold
		)
	);

	// Strain relief, tapering into the cable.
	const relief = new CylinderGeometry(RELIEF.r1, RELIEF.r0, RELIEF.len, 28, 1, true).rotateX(Math.PI / 2);
	add(new Mesh(relief, overmold)).position.z = BODY.len + RELIEF.len / 2 - 0.4;

	// The cable: straight out of the relief, then a lazy curve down and away, well past the edge of the frame.
	const z0 = BODY.len + RELIEF.len - 0.6;
	const curve = new CatmullRomCurve3(
		[
			new Vector3(0, 0, z0),
			new Vector3(0, -0.3, z0 + 10),
			new Vector3(0.5, -4, z0 + 24),
			new Vector3(1.5, -18, z0 + 36),
			new Vector3(3, -48, z0 + 42),
			new Vector3(4, -110, z0 + 44),
			new Vector3(4, -400, z0 + 44)
		],
		false,
		'centripetal'
	);
	add(new Mesh(new TubeGeometry(curve, 220, CABLE_R, 14, false), overmold));

	return {
		group,
		meshes,
		setOut(mm: number) {
			group.position.z = mm;
			group.visible = mm < 240;
		}
	};
}
