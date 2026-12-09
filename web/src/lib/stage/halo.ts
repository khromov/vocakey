// The BOOT key's halo: while the key is held, a soft emerald bloom round it and thin arcs going out from the edge, in
// the same hairline language as the Bluetooth rings. The key is black on a black case, and without this the "Hold to
// talk" chapter reads as a picture of the front.
//
// One quad and a shader. It hangs on the key's anchor (Device.bootAnchor, +z out of the wall) but always faces the
// camera, so the bloom stays round and the arcs stay hairlines however the device is turned; the arcs point the way
// the wall faces on screen, so they spread out onto the paper instead of across the screen. It draws over the case
// (depth test off: the key is on the case's edge, and a camera-facing quad through it would be cut in half by the wall)
// and fades out as the wall turns away from the viewer, so it never shows through the device.
import { Color, Mesh, PlaneGeometry, ShaderMaterial } from 'three';

/** The device's own emerald (main/ui/ui.cpp, --device-mint). */
const MINT = '#3ddc97';
/** The quad, mm: the arcs fade out before its edge. */
const SIZE = 34;

export interface Halo {
	mesh: Mesh;
	/** `glow` 0..1 (how far the key is pressed) fades the whole effect; `time` in seconds pulses it; `still` (reduced
	 * motion) keeps the bloom and drops the arcs. */
	update(time: number, glow: number, still: boolean): void;
}

export function buildHalo(): Halo {
	const material = new ShaderMaterial({
		uniforms: {
			uTime: { value: 0 },
			uGlow: { value: 0 },
			uStill: { value: 0 },
			uColor: { value: new Color(MINT) }
		},
		vertexShader: /* glsl */ `
			varying vec2 vPos;
			varying vec2 vOut;
			varying float vFacing;
			void main() {
				vec4 centre = modelViewMatrix * vec4(0.0, 0.0, 0.0, 1.0);
				// The view matrix is rigid, so this is the stage's scale for the device (the poses' s).
				float scale = length(modelViewMatrix[0].xyz);
				vec3 wall = normalize(mat3(modelViewMatrix) * vec3(0.0, 0.0, 1.0));
				vFacing = dot(wall, normalize(-centre.xyz));
				// The wall's outward direction on screen: where the arcs go.
				vOut = length(wall.xy) > 1e-4 ? normalize(wall.xy) : vec2(1.0, 0.0);
				vPos = position.xy;
				gl_Position = projectionMatrix * (centre + vec4(position.xy * scale, 0.0, 0.0));
			}
		`,
		fragmentShader: /* glsl */ `
			uniform float uTime;
			uniform float uGlow;
			uniform float uStill;
			uniform vec3 uColor;
			varying vec2 vPos;
			varying vec2 vOut;
			varying float vFacing;
			const float PERIOD = 1.6;
			void main() {
				float d = length(vPos);
				float px = fwidth(d);
				// The bloom: a little taller than wide, like the key, breathing gently while it is held.
				vec2 e = vPos * vec2(1.0, 0.72);
				float breathe = mix(0.86 + 0.14 * sin(uTime * 6.2831853 / PERIOD), 1.0, uStill);
				float bloom = 0.5 * exp(-dot(e, e) / (2.0 * 2.3 * 2.3)) * breathe;
				// Arcs: out of the key towards where the wall faces, spreading and fading as they go.
				float toward = dot(d > 1e-3 ? vPos / d : vOut, vOut);
				float spread = smoothstep(0.2, 0.75, toward);
				float arcs = 0.0;
				for (int k = 0; k < 2; k++) {
					float p = fract(uTime / PERIOD + float(k) * 0.5);
					float r = mix(3.4, 15.0, 1.0 - (1.0 - p) * (1.0 - p));
					float halfWidth = px * 0.75;
					float line = 1.0 - smoothstep(halfWidth, halfWidth + px, abs(d - r));
					arcs += line * smoothstep(0.0, 0.12, p) * pow(1.0 - p, 1.4);
				}
				arcs *= spread * (1.0 - uStill);
				float a = (bloom + 0.95 * arcs) * uGlow * smoothstep(0.08, 0.35, vFacing);
				gl_FragColor = vec4(uColor, min(a, 1.0));
				#include <colorspace_fragment>
			}
		`,
		transparent: true,
		depthTest: false,
		depthWrite: false,
		toneMapped: false
	});
	const mesh = new Mesh(new PlaneGeometry(SIZE, SIZE), material);
	mesh.name = 'boot-halo';
	mesh.renderOrder = 21; // after the device's glass and the rings
	mesh.frustumCulled = false; // the quad is moved in the vertex shader
	mesh.visible = false;
	return {
		mesh,
		update(time, glow, still) {
			material.uniforms.uTime.value = time;
			material.uniforms.uGlow.value = glow;
			material.uniforms.uStill.value = still ? 1 : 0;
			mesh.visible = glow > 0.002;
		}
	};
}
