import type { BrowserWindow } from "electron";

export interface GlassOptions {
  /** Corner radius in DIPs. Default 8. Becomes 0 while the window is maximized or full screen. */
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

/** Puts the glass behind `win` and keeps it in place. Returns a function that removes it, or null when unsupported. */
export function attach(win: BrowserWindow, options?: GlassOptions): (() => void) | null;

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
  shutdown(): void;
};
