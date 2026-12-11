// Bluetooth: thin emerald rings going out from the device, expanding and fading, on a loop. One quad and a shader,
// so the lines stay a constant hairline at any size and need no geometry per ring. Aimed (setAim), they are strongest
// towards the computer the device is talking to and faint elsewhere, so they read as the link between the two.
import { Color, DoubleSide, Mesh, PlaneGeometry, ShaderMaterial, Vector2 } from 'three';

/** The device's own emerald (main/ui/ui.cpp, --device-mint). */
const MINT = '#3ddc97';
const SIZE = 300; // mm: the quad; the rings fade out before its edge

export interface Rings {
	mesh: Mesh;
	/** `strength` 0..1 fades the whole effect; `time` in seconds drives the loop; `still` freezes it (reduced motion). */
	update(time: number, strength: number, still: boolean): void;
	/** Towards (`x`, `y`) in the rings' plane, mm; `focus` 0 = all round alike, 1 = mostly that way. */
	setAim(x: number, y: number, focus: number): void;
}

export function buildRings(): Rings {
	const material = new ShaderMaterial({
		uniforms: {
			uTime: { value: 0 },
			uStrength: { value: 0 },
			uStill: { value: 0 },
			uColor: { value: new Color(MINT) },
			uR0: { value: 27 },
			uR1: { value: 120 },
			uAim: { value: new Vector2(1, 0) },
			uFocus: { value: 0 }
		},
		vertexShader: /* glsl */ `
			varying vec2 vPos;
			void main() {
				vPos = position.xy;
				gl_Position = projectionMatrix * modelViewMatrix * vec4(position, 1.0);
			}
		`,
		fragmentShader: /* glsl */ `
			uniform float uTime;
			uniform float uStrength;
			uniform float uStill;
			uniform vec3 uColor;
			uniform float uR0;
			uniform float uR1;
			uniform vec2 uAim;
			uniform float uFocus;
			varying vec2 vPos;
			const float PERIOD = 2.8;
			void main() {
				float d = length(vPos);
				float px = fwidth(d);
				// Full within about 40 degrees of the aim, fading to a faint trace behind.
				float toward = dot(d > 1e-3 ? vPos / d : uAim, uAim);
				float aim = mix(1.0, 0.14 + 0.86 * smoothstep(0.1, 0.78, toward), uFocus);
				float a = 0.0;
				for (int k = 0; k < 3; k++) {
					float p = fract(uTime / PERIOD + float(k) / 3.0);
					p = mix(p, (float(k) + 0.6) / 3.4, uStill);
					// Fast out of the device, slowing as it spreads.
					float r = mix(uR0, uR1, 1.0 - (1.0 - p) * (1.0 - p));
					float halfWidth = px * mix(0.55, 0.3, p);
					float line = 1.0 - smoothstep(halfWidth, halfWidth + px, abs(d - r));
					float fade = 0.85 * smoothstep(0.0, 0.1, p) * pow(1.0 - p, 1.5);
					a += line * fade;
				}
				gl_FragColor = vec4(uColor, min(a, 1.0) * aim * uStrength);
				#include <colorspace_fragment>
			}
		`,
		transparent: true,
		depthWrite: false,
		side: DoubleSide,
		toneMapped: false
	});
	const mesh = new Mesh(new PlaneGeometry(SIZE, SIZE), material);
	mesh.name = 'bluetooth-rings';
	mesh.renderOrder = 20;
	return {
		mesh,
		update(time, strength, still) {
			material.uniforms.uTime.value = time;
			material.uniforms.uStrength.value = strength;
			material.uniforms.uStill.value = still ? 1 : 0;
			mesh.visible = strength > 0.002;
		},
		setAim(x, y, focus) {
			const l = Math.hypot(x, y);
			if (l > 1e-6) material.uniforms.uAim.value.set(x / l, y / l);
			material.uniforms.uFocus.value = focus;
		}
	};
}
