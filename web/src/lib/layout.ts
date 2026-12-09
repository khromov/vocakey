// Layout numbers that CSS and the 3D stage must agree on.

/**
 * The story's box, px. On wider screens the chapter text and the device sit in a centred box this wide instead of at
 * the viewport's edges. Must equal --story-max in styles/tokens.css.
 */
export const STORY_MAX = 1560;

/** The story's box for a viewport: its left edge and width, px. */
export function storyBox(viewportWidth: number): { left: number; width: number } {
	const width = Math.min(viewportWidth, STORY_MAX);
	return { left: (viewportWidth - width) / 2, width };
}
