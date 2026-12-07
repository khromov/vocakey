<!--
	The price sticker: a soft twelve-pointed star in the device's emerald, the price at its centre in the display face.
	It lands once, with a little give, and then stays still: a price is not news that needs to keep moving. Assistive
	tech hears `label` once; everything drawn is decoration.

	Sized by `size` (any CSS length), else by --badge-size from the parent, else 128px. Everything inside scales with
	it. `animated={false}` draws it still and fully there, for a still image (the share card). Animated, it lands when
	`show` turns true; with reduced motion it only fades in.
-->
<script module lang="ts">
	/**
	 * A rounded star as an SVG path in a 200-unit box centred on 0: `points` tips on a circle of radius 100, and as
	 * many valleys between them at `inner` times that. Every corner is rounded by a circular arc that takes a share of
	 * the two edges beside it: the tips a generous share, so they read as soft points rather than spikes; the valleys a
	 * smaller one, so the points stay distinct at small sizes. The shares must add up to at most 1.
	 */
	function roundedStar(points: number, inner: number, tipShare: number, valleyShare: number): string {
		const corners: [number, number][] = [];
		for (let k = 0; k < 2 * points; k++) {
			const angle = -Math.PI / 2 + (k * Math.PI) / points;
			const r = k % 2 ? 100 * inner : 100;
			corners.push([r * Math.cos(angle), r * Math.sin(angle)]);
		}
		// A regular star's edges are all the same length, and its tips (and its valleys) all the same angle
		const [tx, ty] = corners[0];
		const [vx, vy] = corners[1];
		const edge = Math.hypot(vx - tx, vy - ty);
		const n = (x: number) => +x.toFixed(2);

		let d = '';
		corners.forEach(([cx, cy], k) => {
			const [px, py] = corners[(k + corners.length - 1) % corners.length];
			const [qx, qy] = corners[(k + 1) % corners.length];
			// Unit vectors from this corner along its two edges, and the angle between them
			const ux = (px - cx) / edge;
			const uy = (py - cy) / edge;
			const wx = (qx - cx) / edge;
			const wy = (qy - cy) / edge;
			const angle = Math.acos(ux * wx + uy * wy);
			const valley = k % 2 === 1;
			// The arc meets each edge this far from the corner; a circle tangent to both edges there has this radius
			const along = (valley ? valleyShare : tipShare) * edge;
			const radius = along * Math.tan(angle / 2);
			// Going round clockwise (SVG's y points down), a tip turns clockwise and a valley back the other way
			const sweep = valley ? 0 : 1;
			d +=
				`${k ? 'L' : 'M'}${n(cx + ux * along)} ${n(cy + uy * along)}` +
				`A${n(radius)} ${n(radius)} 0 0 ${sweep} ${n(cx + wx * along)} ${n(cy + wy * along)}`;
		});
		return d + 'Z';
	}

	/** Twelve points: enough to read as a seal, few enough that each one stays distinct. */
	const STAR = roundedStar(12, 0.8, 0.5, 0.3);

	/**
	 * Where the sticker goes on the device in the hero pose, for the page and the share image alike: its centre from the
	 * centre of the device, and its size, in units of the device's height on screen (y is down).
	 *
	 * Measured by projecting the case and the display through the stage's camera (stage/stage.ts, stage/poses.ts'
	 * hello): the case's top right corner is at (0.39, -0.44) and the display's at (0.21, -0.40), the same at every
	 * size since the stage frames the device by its height. From (0.44, -0.49) the sticker reaches about 0.1 into the
	 * case and stays 0.08 clear of the display, and still 0.04 at the extremes of the idle float and pointer parallax.
	 */
	export const ON_DEVICE = { x: 0.44, y: -0.49, size: 0.34 } as const;
</script>

<script lang="ts">

	interface Props {
		/** What a screen reader says, once. */
		label?: string;
		/** The drawn price. A leading currency sign is set small and raised, as on a price tag. */
		price?: string;
		/** A CSS length. */
		size?: string;
		animated?: boolean;
		/** When animated: false keeps it unseen, true lands it (the page passes the stage's "intro settled"). */
		show?: boolean;
	}
	let { label = 'About $30 of hardware', price = '$30', size, animated = true, show = true }: Props = $props();

	const parts = $derived(/^(\D*)(.*)$/.exec(price) ?? ['', '', price]);
	const sign = $derived(parts[1]);
	const amount = $derived(parts[2]);

	/**
	 * Animated, it waits unseen until `show`: the page sets that when the stage says its intro spin has come to rest
	 * (stage.ts onSettled), so the sticker never lands on a turning device, however slow the machine or however late
	 * the visitor scrolls back to the top. With reduced motion the stage is at rest from the start.
	 */
	const started = $derived(animated && show);
</script>

<span
	class="badge"
	class:waiting={animated && !started}
	class:animated={started}
	style:--badge-size={size}
>
	<span class="visually-hidden">{label}</span>
	<span class="sticker" aria-hidden="true">
		<svg class="star" viewBox="-100 -100 200 200" focusable="false"><path d={STAR} /></svg>
		<svg class="face" viewBox="-100 -100 200 200" focusable="false">
			<circle class="rule" r="69" />
			<!-- On the alphabetic baseline, which every browser places alike: the figures' middle is the badge's -->
			<text class="price" y="24" text-anchor="middle"
				>{#if sign}<tspan class="sign" dy="-20">{sign}</tspan>{/if}<tspan dy={sign ? 20 : 0}>{amount}</tspan></text
			>
		</svg>
	</span>
</span>

<style>
	.badge {
		display: inline-block;
		width: var(--badge-size, 128px);
		aspect-ratio: 1;
		flex: none;
	}

	.sticker,
	svg {
		display: block;
		width: 100%;
		height: 100%;
	}

	.sticker {
		position: relative;
		color: var(--ink);
	}
	/* Its shadow: a soft disc under the star (a drop-shadow on the star would follow its points, and its landing would
	   filter it again every frame). The device's green, deepened, so it reads as lifted off the paper, not grey. */
	.sticker::before {
		content: '';
		position: absolute;
		inset: 10%;
		border-radius: 50%;
		box-shadow:
			0 3px 6px -2px rgb(13 13 12 / 0.16),
			0 16px 34px -10px color-mix(in srgb, var(--accent-ink) 50%, transparent);
	}

	svg {
		position: absolute;
		inset: 0;
		overflow: visible;
	}

	.star path {
		fill: var(--device-mint);
	}

	.rule {
		fill: none;
		stroke: currentColor;
		stroke-opacity: 0.2;
		stroke-width: 1.1;
	}

	.price {
		font-family: var(--display-family);
		font-weight: var(--display-weight);
		font-size: 76px;
		letter-spacing: -0.02em;
		fill: currentColor;
	}
	.sign {
		font-size: 40px;
	}

	/* In: it lands with a little give once shown, and stays put. */
	.waiting {
		visibility: hidden;
	}
	.animated {
		animation: land 0.9s cubic-bezier(0.3, 1.35, 0.5, 1) both;
	}
	@keyframes land {
		from {
			opacity: 0;
			transform: scale(0.5) rotate(-24deg);
		}
		40% {
			opacity: 1;
		}
	}
	@keyframes appear {
		from {
			opacity: 0;
		}
	}

	@media (prefers-reduced-motion: reduce) {
		.animated {
			animation: appear 0.4s ease-out 0.2s both;
		}
	}
</style>
