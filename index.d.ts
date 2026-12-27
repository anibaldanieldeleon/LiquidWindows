import type { BrowserWindow } from "electron";

/** A card on your page that is a lens of its own, such as a chat bubble. DIPs, counted from the glass's top left. */
export interface GlassBox {
  x: number;
  y: number;
  width: number;
  height: number;
  /** Default 0. */
  cornerRadius?: number;
  /** The lens is cut to this rectangle, as a scrolled list cuts its rows. Default: not cut. */
  clip?: { x: number; y: number; width: number; height: number };
  /** 0 to 1: how much a bright backdrop is pulled down, so white text on the card stays readable. Default 0. */
  dimBright?: number;
}

export interface GlassOptions {
  /** Where the glass goes, in DIPs from the content's top left. Default 0. */
  x?: number;
  y?: number;
  /** Size in DIPs. Default 0: to the content's edge. */
  width?: number;
  height?: number;
  /** Lenses inside the glass, at most 64. A new list replaces the old one. */
  boxes?: GlassBox[];
  /** Corner radius in DIPs. Default 8. Becomes 0 while glass over the whole window is maximized or full screen. */
  cornerRadius?: number;
  /** Blur in points. Default 1.7, the measured macOS 26 clear glass. */
  blur?: number;
  /** Strength of the edge lens. Default 70, the measured macOS 26 lens; 0 turns refraction off. */
  displacementScale?: number;
  /** Color saturation of what shows through. Default 1.08. */
  saturation?: number;
  /**
   * Request content protection so the glass can use Desktop Duplication.
   * Default false: the glass reads the screen with the Magnification API
   * and the window stays visible to capture.
   */
  hideFromCapture?: boolean;
}

/** One piece of glass. Call it to remove the glass; closing the window removes it too. */
export interface Glass {
  (): void;
  /** Moves, resizes or restyles the glass; options you leave out stay as they are. False when it is gone. */
  update(options: Omit<GlassOptions, "hideFromCapture">): boolean;
  /** "plain": Windows gives no picture of the screen right now (a locked desktop, some remote sessions), so the glass is a plain tint. */
  state(): "live" | "plain" | "gone";
}

/** Puts glass behind `win` or a part of it and keeps it in place. Attach again for more pieces. Null when unsupported. */
export function attach(win: BrowserWindow, options?: GlassOptions): Glass | null;

/** True on Windows when the addon loaded and the GPU can run it. */
export function isSupported(): boolean;

export interface PhysicalRect { x: number; y: number; width: number; height: number }
export interface PanelParams {
  cornerRadius: number;
  blurSigma: number;
  displacementScale: number;
  aberrationIntensity: number;
  saturation: number;
}

/** The raw addon, for full control: rectangles are physical screen pixels. Null when it can't load. */
export const native: null | {
  isSupported(): boolean;
  createPanel(options: PhysicalRect & PanelParams & { dpr: number; anchorHwnd: Buffer; excludeFromCapture: boolean }): number;
  destroyPanel(id: number): void;
  showPanel(id: number, fadeMs: number): void;
  hidePanel(id: number, fadeMs: number): void;
  setPanelBounds(id: number, bounds: PhysicalRect): void;
  setPanelParams(id: number, params: PanelParams): void;
  /** 10 numbers a box, in the panel's pixels: x, y, width, height, radius, the clip's left, top, right and bottom, and 0 to 1 for dimming. */
  setPanelShapes(id: number, numbers: number[]): void;
  isPlain(id: number): boolean;
  shutdown(): void;
};
