// A soft contact shadow on an invisible floor under the device (after three.js's webgl_shadow_contact example): the
// casters are rendered from below into a small target as "how close to the floor", blurred twice, and the result is
// laid on the floor as a dark, transparent texture. It follows every pose because it is the device, seen from below.
import {
	Group,
	Mesh,
	MeshBasicMaterial,
	MeshDepthMaterial,
	OrthographicCamera,
	PlaneGeometry,
	ShaderMaterial,
	WebGLRenderTarget,
	type Object3D,
	type Scene,
	type WebGLRenderer
} from 'three';
import { HorizontalBlurShader } from 'three/addons/shaders/HorizontalBlurShader.js';
import { VerticalBlurShader } from 'three/addons/shaders/VerticalBlurShader.js';

/** The layer the shadow camera sees: only the meshes that cast. */
export const CASTER_LAYER = 1;

export interface ContactShadowOptions {
	/** Floor size, mm (square). */
	size: number;
	/** From the floor up to where a caster stops darkening it, mm. */
	height: number;
	resolution: number;
	blur: number;
	darkness: number;
	opacity: number;
}

export class ContactShadow {
	readonly group = new Group();
	private readonly target: WebGLRenderTarget;
	private readonly targetBlur: WebGLRenderTarget;
	private readonly camera: OrthographicCamera;
	private readonly depthMaterial: MeshDepthMaterial;
	private readonly hBlur: ShaderMaterial;
	private readonly vBlur: ShaderMaterial;
	private readonly blurPlane: Mesh;
	private readonly plane: Mesh;
	private readonly planeMaterial: MeshBasicMaterial;
	private readonly geometry: PlaneGeometry;
	private scale = 1;

	constructor(private readonly opts: ContactShadowOptions) {
		const { size, height, resolution } = opts;
		this.target = new WebGLRenderTarget(resolution, resolution);
		this.target.texture.generateMipmaps = false;
		this.targetBlur = new WebGLRenderTarget(resolution, resolution);
		this.targetBlur.texture.generateMipmaps = false;

		this.geometry = new PlaneGeometry(size, size).rotateX(Math.PI / 2);
		this.planeMaterial = new MeshBasicMaterial({
			map: this.target.texture,
			opacity: opts.opacity,
			transparent: true,
			depthWrite: false,
			toneMapped: false
		});
		this.plane = new Mesh(this.geometry, this.planeMaterial);
		this.plane.name = 'contact-shadow';
		this.plane.renderOrder = 1;
		// The target is rendered looking up, so its image is mirrored on the floor.
		this.plane.scale.y = -1;
		this.group.add(this.plane);

		this.blurPlane = new Mesh(this.geometry);
		this.blurPlane.visible = false;
		this.blurPlane.layers.set(CASTER_LAYER);
		this.group.add(this.blurPlane);

		this.camera = new OrthographicCamera(-size / 2, size / 2, size / 2, -size / 2, 0, height);
		this.camera.rotation.x = Math.PI / 2; // look up from the floor
		this.camera.layers.set(CASTER_LAYER);
		this.group.add(this.camera);

		// Black, more opaque the closer a surface is to the floor.
		this.depthMaterial = new MeshDepthMaterial();
		const darkness = { value: opts.darkness };
		this.depthMaterial.onBeforeCompile = (shader) => {
			shader.uniforms.darkness = darkness;
			shader.fragmentShader =
				'uniform float darkness;\n' +
				shader.fragmentShader.replace(
					'gl_FragColor = vec4( vec3( 1.0 - fragCoordZ ), opacity );',
					'gl_FragColor = vec4( vec3( 0.0 ), ( 1.0 - fragCoordZ ) * darkness );'
				);
		};
		this.depthMaterial.depthTest = false;
		this.depthMaterial.depthWrite = false;

		this.hBlur = new ShaderMaterial(HorizontalBlurShader);
		this.hBlur.depthTest = false;
		this.vBlur = new ShaderMaterial(VerticalBlurShader);
		this.vBlur.depthTest = false;
	}

	/**
	 * Scales the floor, its camera's frustum and depth range together. The group itself must not be scaled: three.js
	 * cameras ignore their parents' scale, so a scaled group would leave the camera seeing a different patch of floor
	 * from the one its texture is laid on (and every blur pass would enlarge the shadow again).
	 */
	setScale(scale: number): void {
		if (scale === this.scale) return;
		this.scale = scale;
		const half = (this.opts.size / 2) * scale;
		this.camera.left = this.camera.bottom = -half;
		this.camera.right = this.camera.top = half;
		this.camera.far = this.opts.height * scale;
		this.camera.updateProjectionMatrix();
		this.plane.scale.set(scale, -1, scale);
		this.blurPlane.scale.set(scale, 1, scale);
	}

	/** Marks `o` (and its children) as casting. */
	cast(o: Object3D): void {
		o.traverse((c) => c.layers.enable(CASTER_LAYER));
	}

	setOpacity(opacity: number): void {
		this.planeMaterial.opacity = opacity;
	}

	/** Renders the shadow into its texture. Call before the main render, whenever the casters moved. */
	render(renderer: WebGLRenderer, scene: Scene): void {
		const clearAlpha = renderer.getClearAlpha();
		renderer.setClearAlpha(0);
		this.plane.visible = false;
		scene.overrideMaterial = this.depthMaterial;
		renderer.setRenderTarget(this.target);
		renderer.render(scene, this.camera);
		scene.overrideMaterial = null;
		this.blur(renderer, this.opts.blur);
		this.blur(renderer, this.opts.blur * 0.4);
		renderer.setRenderTarget(null);
		renderer.setClearAlpha(clearAlpha);
		this.plane.visible = true;
	}

	private blur(renderer: WebGLRenderer, amount: number): void {
		const step = amount / this.opts.resolution;
		this.blurPlane.visible = true;
		this.blurPlane.material = this.hBlur;
		this.hBlur.uniforms.tDiffuse.value = this.target.texture;
		this.hBlur.uniforms.h.value = step;
		renderer.setRenderTarget(this.targetBlur);
		renderer.render(this.blurPlane, this.camera);
		this.blurPlane.material = this.vBlur;
		this.vBlur.uniforms.tDiffuse.value = this.targetBlur.texture;
		this.vBlur.uniforms.v.value = step;
		renderer.setRenderTarget(this.target);
		renderer.render(this.blurPlane, this.camera);
		this.blurPlane.visible = false;
	}

	dispose(): void {
		this.target.dispose();
		this.targetBlur.dispose();
		this.geometry.dispose();
		this.planeMaterial.dispose();
		this.depthMaterial.dispose();
		this.hBlur.dispose();
		this.vBlur.dispose();
	}
}
