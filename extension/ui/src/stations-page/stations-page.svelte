<!--
  Every station this module knows, live, and a way to send a spool to one.
-->
<script lang="ts">
  import { Badge, Button, Card, CardContent, CardHeader, CardTitle } from '@prusa/connect-ui';
  import { formatDateTime, formatNumber } from '@prusa/connect-ui/i18n';

  import {
    type Assets,
    type MaterialRow,
    forgetStation,
    pairStation,
    readAssets,
    readStations,
    Refused,
    renameStation,
    searchMaterials,
    sendSpool,
    setLanguage,
    setSkin,
    type SpoolRow,
    spoolsOf,
    type Station,
    swatch,
    unpairStation,
    uploadFirmware,
    withdraw,
    withdrawFirmware,
  } from '../api';
  import { heldHost } from '../host';
  import EmptyCard from './empty-card.svelte';
  import LooksCard from './looks-card.svelte';

  const host = heldHost();
  const t = host.t;

  let stations = $state<Station[] | undefined>(undefined);
  let problem = $state('');
  let notice = $state('');

  // The station a spool is being chosen for, and the choice in progress.
  let choosingFor = $state('');
  let query = $state('');
  let materials = $state<MaterialRow[]>([]);
  let material = $state<MaterialRow | undefined>(undefined);
  let spools = $state<SpoolRow[]>([]);
  let searching = $state(false);

  let renaming = $state('');
  let newName = $state('');

  // Pairing: the code typed for a station, and an unpairing to confirm.
  let codes = $state<Record<string, string>>({});
  let unpairing = $state('');

  const pair = async (station: Station): Promise<void> => {
    try {
      await pairStation(station.id, (codes[station.id] ?? '').replace(/\s/g, ''));
      codes[station.id] = '';
      notice = t('pair.done', { station: station.name });
      await load();
    } catch (error) {
      problem = explain(error);
    }
  };

  const unpair = async (station: Station): Promise<void> => {
    try {
      await unpairStation(station.id);
      unpairing = '';
      await load();
    } catch (error) {
      problem = explain(error);
    }
  };

  const forget = async (station: Station): Promise<void> => {
    try {
      await forgetStation(station.id);
      await load();
    } catch (error) {
      problem = explain(error);
    }
  };

  // Firmware: the station an upload is running for.
  let uploading = $state('');

  const offerFirmware = async (station: Station, input: HTMLInputElement): Promise<void> => {
    const file = input.files?.[0];
    input.value = '';
    if (!file) return;

    uploading = station.id;
    problem = '';
    notice = '';
    try {
      const offer = await uploadFirmware(station.id, file);
      notice = t('firmware.offered', { version: offer.version, station: station.name });
      await load();
    } catch (error) {
      problem = explain(error);
    } finally {
      uploading = '';
    }
  };

  const withdrawOffer = async (station: Station): Promise<void> => {
    try {
      await withdrawFirmware(station.id);
      await load();
    } catch (error) {
      problem = explain(error);
    }
  };

  let looks = $state<Assets>({ languages: [], skins: [] });

  const loadLooks = async (): Promise<void> => {
    try {
      looks = await readAssets();
    } catch (error) {
      problem = explain(error);
    }
  };

  $effect(() => {
    void loadLooks();
  });

  const choose = async (change: () => Promise<unknown>): Promise<void> => {
    try {
      await change();
      await load();
    } catch (error) {
      problem = explain(error);
    }
  };

  const explain = (error: unknown): string => {
    if (error instanceof Refused && error.code) {
      return t(`error.${error.code}`, { detail: error.message });
    }

    return t('page.failed', { detail: String(error) });
  };

  const load = async (signal?: AbortSignal): Promise<void> => {
    try {
      stations = await readStations(signal);
      problem = '';
    } catch (error) {
      if (!signal?.aborted) problem = explain(error);
    }
  };

  $effect(() => {
    const stop = new AbortController();
    void load(stop.signal);
    const timer = setInterval(() => void load(stop.signal), 1500);
    const leave = (): void => {
      clearInterval(timer);
      stop.abort();
    };
    host.signal.addEventListener('abort', leave, { once: true });

    return leave;
  });

  const search = async (): Promise<void> => {
    searching = true;
    material = undefined;
    spools = [];
    try {
      materials = await searchMaterials(query.trim());
    } catch (error) {
      problem = explain(error);
    } finally {
      searching = false;
    }
  };

  const pick = async (row: MaterialRow): Promise<void> => {
    material = row;
    try {
      spools = await spoolsOf(row.uuid);
    } catch (error) {
      problem = explain(error);
    }
  };

  const send = async (station: Station, spool: SpoolRow): Promise<void> => {
    try {
      await sendSpool(station.id, spool.id);
      notice = t('page.sent', { spool: `${spool.brand} ${spool.material}`, station: station.name });
      choosingFor = '';
      await load();
    } catch (error) {
      problem = explain(error);
    }
  };

  const saveName = async (station: Station): Promise<void> => {
    try {
      await renameStation(station.id, newName.trim());
      renaming = '';
      await load();
    } catch (error) {
      problem = explain(error);
    }
  };

  const field = 'h-8 rounded-sm border border-border bg-background px-2 text-sm text-foreground';
</script>

<section class="flex flex-col gap-4">
  <header class="flex flex-wrap items-center justify-between gap-3">
    <h1 class="text-lg font-semibold">{t('page.title')}</h1>
  </header>

  <p class="text-sm text-muted-foreground">{t('page.intro')}</p>

  {#if problem}<p aria-live="polite" class="text-sm text-destructive-text">{problem}</p>{/if}
  {#if notice}<p aria-live="polite" class="text-sm">{notice}</p>{/if}

  {#if !stations}
    <p class="text-sm text-muted-foreground">{t('page.loading')}</p>
  {:else if stations.length === 0}
    <Card>
      <CardContent>
        <p class="text-sm">{t('page.none')}</p>
      </CardContent>
    </Card>
  {/if}

  {#each stations ?? [] as station (station.id)}
    <Card>
      <CardHeader>
        <CardTitle>
          <span class="flex flex-wrap items-center gap-2">
            {station.name}
            <Badge variant={station.live?.online ? 'success' : 'secondary'}>
              {station.live?.online ? t('station.online') : t('station.offline')}
            </Badge>
            {#if station.pairing.state === 'paired'}
              <Badge variant="secondary">{t('pair.paired')}</Badge>
            {:else if station.pairing.state === 'unknown'}
              <Badge variant="destructive">{t('pair.unknown')}</Badge>
            {:else}
              <Badge variant="destructive">{t('pair.not_paired')}</Badge>
            {/if}
            <span class="text-xs font-normal text-muted-foreground">{station.id} · {station.firmware}</span>
          </span>
        </CardTitle>
      </CardHeader>
      <CardContent>
        <div class="flex flex-col gap-3">
          {#if station.pairing.by_other}
            <p class="text-sm text-muted-foreground">{t('pair.by_other')}</p>
          {/if}
          {#if station.pairing.state === 'pending'}
            <form
              class="flex flex-wrap items-center gap-2 text-sm"
              onsubmit={(event) => {
                event.preventDefault();
                void pair(station);
              }}
            >
              {t('pair.enter')}
              <input
                class={field}
                bind:value={codes[station.id]}
                inputmode="numeric"
                autocomplete="off"
                maxlength="7"
                required
                aria-label={t('pair.code')}
              />
              <Button type="submit" size="sm">{t('pair.pair')}</Button>
            </form>
          {:else if station.pairing.state === 'none'}
            <p class="text-sm text-muted-foreground">{t('pair.waiting')}</p>
          {/if}

          {#if station.live?.online}
            <p class="text-2xl font-semibold tabular-nums">
              {t('station.gross', { grams: formatNumber(station.live.gross_g, { maximumFractionDigits: 1 }) })}
              {#if !station.live.stable}<span class="text-sm font-normal text-muted-foreground">
                  {t('station.settling')}</span
                >{/if}
            </p>
            <p class="text-sm text-muted-foreground">
              {station.live.tag_uid ? t('station.tag', { uid: station.live.tag_uid }) : t('station.no_tag')}
            </p>
          {:else}
            <p class="text-sm text-muted-foreground">{t('station.last_seen', { when: formatDateTime(station.last_seen) })}</p>
          {/if}

          {#if station.selection}
            <p class="flex flex-wrap items-center gap-2 text-sm">
              {t('station.waiting', { spool: station.selection.spool_id ?? '' })}
              {#if !station.pairing.by_other}
                <Button variant="ghost" size="sm" onclick={() => void withdraw(station.id).then(() => load())}>
                  {t('station.withdraw')}
                </Button>
              {/if}
            </p>
          {/if}

          {#if !station.pairing.by_other}
            <div class="flex flex-wrap gap-2">
              <Button
                size="sm"
                onclick={() => {
                  choosingFor = choosingFor === station.id ? '' : station.id;
                  materials = [];
                  material = undefined;
                  spools = [];
                }}
              >
                {t('station.choose')}
              </Button>
              <Button
                variant="ghost"
                size="sm"
                onclick={() => {
                  renaming = station.id;
                  newName = station.name;
                }}>{t('station.rename')}</Button
              >
              {#if station.pairing.state === 'paired' && unpairing !== station.id}
                <Button variant="ghost" size="sm" onclick={() => (unpairing = station.id)}>{t('pair.unpair')}</Button>
              {/if}
              {#if station.pairing.state === 'pending' || station.pairing.state === 'none'}
                <Button variant="ghost" size="sm" onclick={() => void forget(station)}>{t('pair.forget')}</Button>
              {/if}
            </div>
          {/if}

          {#if station.pairing.state === 'paired' && station.pairing.paired_by_you}
            <div class="flex flex-col gap-1 text-sm">
              <span class="font-semibold">{t('firmware.title')}</span>
              {#if station.update?.offer}
                <p class="flex flex-wrap items-center gap-2">
                  {t('firmware.offer', {
                    version: station.update.offer.version,
                    size: formatNumber(station.update.offer.size / 1048576, { maximumFractionDigits: 2 }),
                  })}
                  <Button variant="ghost" size="sm" onclick={() => void withdrawOffer(station)}>
                    {t('firmware.withdraw')}
                  </Button>
                </p>
              {/if}
              {#if station.update?.result}
                <p class={station.update.result.ok ? '' : 'text-destructive-text'}>
                  {station.update.result.ok
                    ? t('firmware.ok', {
                        version: station.update.result.version,
                        at: formatDateTime(station.update.result.at),
                      })
                    : t('firmware.failed', {
                        version: station.update.result.version,
                        reason: station.update.result.reason ?? '',
                      })}
                </p>
              {/if}
              <label class="flex flex-wrap items-center gap-2">
                {t('firmware.upload')}
                <input
                  type="file"
                  accept=".pssfw"
                  disabled={uploading === station.id}
                  onchange={(event) => void offerFirmware(station, event.currentTarget)}
                />
              </label>
              <span class="text-muted-foreground">{t('firmware.help')}</span>
            </div>
          {/if}

          {#if unpairing === station.id}
            <p class="flex flex-wrap items-center gap-2 text-sm">
              {t('pair.unpair_confirm')}
              <Button variant="destructive" size="sm" onclick={() => void unpair(station)}>{t('pair.unpair')}</Button>
              <Button variant="ghost" size="sm" onclick={() => (unpairing = '')}>{t('page.cancel')}</Button>
            </p>
          {/if}

          <div class="flex flex-wrap items-center gap-3 text-sm">
            <label class="flex items-center gap-2">
              {t('station.language')}
              <select
                class={field}
                disabled={station.pairing.by_other}
                value={station.lang}
                onchange={(event) => void choose(() => setLanguage(station.id, event.currentTarget.value))}
              >
                {#each looks.languages as lang (lang.id)}
                  <option value={lang.id}>{lang.name}</option>
                {/each}
              </select>
            </label>
            <label class="flex items-center gap-2">
              {t('station.skin')}
              <select
                class={field}
                disabled={station.pairing.by_other}
                value={station.skin}
                onchange={(event) => void choose(() => setSkin(station.id, event.currentTarget.value))}
              >
                {#each looks.skins as skin (skin.id)}
                  <option value={skin.id}>{skin.name}</option>
                {/each}
              </select>
            </label>
          </div>

          {#if renaming === station.id}
            <form
              class="flex flex-wrap items-center gap-2"
              onsubmit={(event) => {
                event.preventDefault();
                void saveName(station);
              }}
            >
              <input class={field} bind:value={newName} maxlength="40" required aria-label={t('station.name')} />
              <Button type="submit" size="sm">{t('page.save')}</Button>
              <Button variant="ghost" size="sm" onclick={() => (renaming = '')}>{t('page.cancel')}</Button>
            </form>
          {/if}

          {#if choosingFor === station.id}
            <div class="flex flex-col gap-3 rounded-md border border-border p-3">
              <form
                class="flex flex-wrap items-center gap-2"
                onsubmit={(event) => {
                  event.preventDefault();
                  void search();
                }}
              >
                <input class={field} bind:value={query} placeholder={t('choose.search')} aria-label={t('choose.search')} />
                <Button type="submit" size="sm" pending={searching}>{t('choose.find')}</Button>
              </form>

              {#if !material}
                <ul class="flex flex-col gap-1">
                  {#each materials as row (row.uuid)}
                    <li>
                      <button
                        class="flex w-full items-center gap-2 rounded-sm px-2 py-1 text-left text-sm hover:bg-muted"
                        onclick={() => void pick(row)}
                      >
                        <span class="size-3 rounded-full border border-border" style:background={swatch(row.color)}></span>
                        <span class="font-medium">{row.brand}</span>
                        <span>{row.name}</span>
                        <span class="text-muted-foreground">{t('choose.spools', { count: row.spools })}</span>
                      </button>
                    </li>
                  {/each}
                </ul>
              {:else}
                <p class="text-sm font-medium">{material.brand} {material.name}</p>
                {#if spools.length === 0}
                  <p class="text-sm text-muted-foreground">{t('choose.no_spools')}</p>
                {/if}
                <ul class="flex flex-col gap-1">
                  {#each spools as spool (spool.id)}
                    <li class="flex flex-wrap items-center justify-between gap-2 text-sm">
                      <span>
                        #{spool.id} · {t('choose.remaining', {
                          grams: formatNumber(spool.remaining_g, { maximumFractionDigits: 0 }),
                        })}
                        {#if spool.location}· {spool.location}{/if}
                        {#if spool.tagged}<Badge variant="secondary">{t('choose.tagged')}</Badge>{/if}
                      </span>
                      <Button size="sm" onclick={() => void send(station, spool)}>{t('choose.send')}</Button>
                    </li>
                  {/each}
                </ul>
                <div>
                  <Button variant="ghost" size="sm" onclick={() => (material = undefined)}>{t('choose.back')}</Button>
                </div>
              {/if}
            </div>
          {/if}
        </div>
      </CardContent>
    </Card>
  {/each}

  <EmptyCard />

  <LooksCard {looks} onchange={loadLooks} />
</section>
