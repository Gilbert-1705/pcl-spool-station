export interface Live {
  station: string;
  gross_g: number;
  stable: boolean;
  tag_uid?: string;
  screen?: string;
  spool_id?: number;
  seen_at: string;
  online: boolean;
  firmware?: string;
}

export interface Selection {
  kind: 'spool' | 'material';
  spool_id?: number;
  material?: string;
}

export interface Station {
  id: string;
  name: string;
  lang: string;
  skin: string;
  firmware: string;
  first_seen: string;
  last_seen: string;
  live: Live | null;
  selection: Selection | null;
  pairing: Pairing;
  update?: FirmwareView;
}

/** A firmware image offered to a station. */
export interface FirmwareOffer {
  version: string;
  sha256: string;
  size: number;
  by: string;
  at: string;
}

/** What a station last reported of an update. */
export interface FirmwareResult {
  version: string;
  ok: boolean;
  reason?: string;
  at: string;
}

export interface FirmwareView {
  offer?: FirmwareOffer;
  result?: FirmwareResult;
}

/** A station's pairing; never the key. */
export interface Pairing {
  /** 'unknown': the pairing could not be read. */
  state: 'paired' | 'pending' | 'none' | 'unknown';
  paired_at?: string;
  paired_by_you?: boolean;
  /** Someone else paired the station; only they may change it. */
  by_other?: boolean;
  pending_expires?: string;
}

export interface MaterialRow {
  uuid: string;
  name: string;
  brand: string;
  type: string;
  color: string;
  spools: number;
}

export interface SpoolRow {
  id: number;
  uuid: string;
  material: string;
  brand: string;
  color: string;
  remaining_g: number;
  location?: string;
  tagged: boolean;
}

// The app loads this bundle from /api/v1/modules/<namespace>/ui/ui/index.js,
// and the module's own routes are under /api/v1/modules/<namespace>/. The
// base is taken from the bundle's own address, which works on every PCL
// release (ModuleHost carries no namespace before v0.1.0-beta.2).
const base = ((): string => {
  const path = new URL(import.meta.url).pathname;
  const cut = path.indexOf('/ui/');

  return cut > 0 ? path.slice(0, cut) : path.replace(/\/[^/]*$/, '');
})();

/** An answer that was not 2xx, with the problem's code when it had one. */
export class Refused extends Error {
  constructor(
    readonly status: number,
    readonly code: string,
    detail: string,
  ) {
    super(detail);
  }
}

const call = async <T>(
  method: string,
  path: string,
  body?: unknown,
  signal?: AbortSignal,
  raw = false,
): Promise<T> => {
  const init: RequestInit = { method, credentials: 'same-origin', signal: signal ?? null };
  if (body !== undefined) {
    init.body = raw ? String(body) : JSON.stringify(body);
    init.headers = { 'Content-Type': 'application/json' };
  }

  // The module's own routes; host.client has no call for them on beta.1.
  // eslint-disable-next-line no-restricted-globals
  const response = await fetch(`${base}${path}`, init);
  const text = await response.text();

  if (!response.ok) {
    let code = '';
    let detail = text;
    try {
      const problem = JSON.parse(text) as {
        code?: string;
        detail?: string;
        title?: string;
        params?: { problems?: string[] };
      };
      code = problem.code ?? '';
      detail = problem.detail ?? problem.title ?? text;
      if (problem.params?.problems?.length) detail += `: ${problem.params.problems.join('; ')}`;
    } catch {
      // Not JSON: the text is the message.
    }
    throw new Refused(response.status, code, detail);
  }

  return (text ? JSON.parse(text) : undefined) as T;
};

export const readStations = async (signal?: AbortSignal): Promise<Station[]> =>
  (await call<{ stations: Station[] }>('GET', '/stations', undefined, signal)).stations;

export const renameStation = (id: string, name: string): Promise<Station> =>
  call('PATCH', `/stations/${encodeURIComponent(id)}`, { name });

export const setLanguage = (id: string, lang: string): Promise<Station> =>
  call('PATCH', `/stations/${encodeURIComponent(id)}`, { lang });

export const setSkin = (id: string, skin: string): Promise<Station> =>
  call('PATCH', `/stations/${encodeURIComponent(id)}`, { skin });

/** A language or skin as the page lists it. */
export interface Asset {
  id: string;
  name: string;
  builtin: boolean;
  uploaded: boolean;
  translated?: number;
  total?: number;
  colors?: Record<string, string>;
}

export interface Assets {
  languages: Asset[];
  skins: Asset[];
}

export type AssetKind = 'languages' | 'skins';

export const readAssets = (signal?: AbortSignal): Promise<Assets> => call('GET', '/assets', undefined, signal);

/** Uploads a file; the server checks it and answers what it found. */
export const uploadAsset = (kind: AssetKind, id: string, text: string): Promise<unknown> =>
  call('PUT', `/${kind}/${encodeURIComponent(id)}`, text, undefined, true);

export const deleteAsset = (kind: AssetKind, id: string): Promise<void> =>
  call('DELETE', `/${kind}/${encodeURIComponent(id)}`);

/** The address to download a file from (English is the template). */
export const assetUrl = (kind: AssetKind, id: string): string => `${base}/${kind}/${encodeURIComponent(id)}`;

/** The id a file names: "code" for a language, "id" for a skin. */
export const idOfFile = (kind: AssetKind, text: string): string => {
  const doc = JSON.parse(text) as { code?: unknown; id?: unknown };
  const id = kind === 'languages' ? doc.code : doc.id;

  return typeof id === 'string' ? id : '';
};

/** Pairs a station with the code its screen shows. */
export const pairStation = (id: string, code: string): Promise<Pairing> =>
  call('POST', `/stations/${encodeURIComponent(id)}/pair`, { code });

export const unpairStation = (id: string): Promise<Pairing> =>
  call('DELETE', `/stations/${encodeURIComponent(id)}/pair`);

/** Takes a station that waits to be paired off the list. */
export const forgetStation = (id: string): Promise<void> => call('DELETE', `/stations/${encodeURIComponent(id)}`);

export const sendSpool = (id: string, spool: number): Promise<Selection> =>
  call('POST', `/stations/${encodeURIComponent(id)}/select`, { kind: 'spool', spool_id: spool });

export const withdraw = (id: string): Promise<void> =>
  call('DELETE', `/stations/${encodeURIComponent(id)}/select`);

export const searchMaterials = async (q: string): Promise<MaterialRow[]> =>
  (await call<{ rows: MaterialRow[] }>('GET', `/device/v1/materials?limit=20&q=${encodeURIComponent(q)}`)).rows;

export const spoolsOf = async (material: string): Promise<SpoolRow[]> =>
  (await call<{ rows: SpoolRow[] }>('GET', `/device/v1/spools?limit=50&material=${encodeURIComponent(material)}`))
    .rows;

/** #RRGGBBAA or #RRGGBB as a CSS colour, or a neutral grey. */
export const swatch = (rgba: string): string => (/^#[0-9a-fA-F]{6,8}$/.test(rgba) ? rgba : '#808080');

/** An empty spool weight the module options offer. */
export interface EmptyPreset {
  label: string;
  grams: number;
}

/** An empty spool a station weighed and saved under a name. */
export interface SavedEmpty extends EmptyPreset {
  id: string;
  station: string;
  by?: string;
  at: string;
}

export interface EmptyWeights {
  presets: EmptyPreset[];
  saved: SavedEmpty[];
}

export const readEmptyWeights = (signal?: AbortSignal): Promise<EmptyWeights> =>
  call('GET', '/empty-weights', undefined, signal);

export const deleteEmptyWeight = (id: string): Promise<void> =>
  call('DELETE', `/empty-weights/${encodeURIComponent(id)}`);

/** Uploads a signed firmware image (.pssfw) and offers it to the station. */
export const uploadFirmware = async (id: string, file: File): Promise<FirmwareOffer> => {
  // The body goes as the bytes of the file; the server stages it.
  // eslint-disable-next-line no-restricted-globals
  const response = await fetch(`${base}/stations/${encodeURIComponent(id)}/firmware`, {
    method: 'PUT',
    credentials: 'same-origin',
    headers: { 'Content-Type': 'application/octet-stream' },
    body: file,
  });
  const text = await response.text();
  if (!response.ok) {
    let code = '';
    let detail = text;
    try {
      const problem = JSON.parse(text) as { code?: string; detail?: string; title?: string };
      code = problem.code ?? '';
      detail = problem.detail ?? problem.title ?? text;
    } catch {
      // Not JSON: the text is the message.
    }
    throw new Refused(response.status, code, detail);
  }
  return (JSON.parse(text) as { offer: FirmwareOffer }).offer;
};

export const withdrawFirmware = (id: string): Promise<void> =>
  call('DELETE', `/stations/${encodeURIComponent(id)}/firmware`);
