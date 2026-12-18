<!--
  Empty spool weights: the presets of the module options, and the spools a
  station weighed empty and saved under a name. Every station offers both.
-->
<script lang="ts">
  import { Badge, Button, Card, CardContent, CardHeader, CardTitle } from '@prusa/connect-ui';
  import { formatDateTime, formatNumber } from '@prusa/connect-ui/i18n';

  import { deleteEmptyWeight, type EmptyWeights, readEmptyWeights, Refused, type SavedEmpty } from '../api';
  import { heldHost } from '../host';

  const host = heldHost();
  const t = host.t;

  let weights = $state<EmptyWeights>({ presets: [], saved: [] });
  let problem = $state('');
  let notice = $state('');

  const explain = (error: unknown): string => {
    if (error instanceof Refused && error.code) {
      return t(`error.${error.code}`, { detail: error.message });
    }

    return t('page.failed', { detail: String(error) });
  };

  const load = async (): Promise<void> => {
    try {
      weights = await readEmptyWeights();
    } catch (error) {
      problem = explain(error);
    }
  };

  $effect(() => {
    void load();
  });

  const remove = async (entry: SavedEmpty): Promise<void> => {
    problem = '';
    notice = '';
    try {
      await deleteEmptyWeight(entry.id);
      notice = t('empty.deleted', { name: entry.label });
      await load();
    } catch (error) {
      problem = explain(error);
    }
  };

  const grams = (g: number): string => `${formatNumber(g, { maximumFractionDigits: 1 })} g`;
</script>

<Card>
  <CardHeader>
    <CardTitle>{t('empty.title')}</CardTitle>
  </CardHeader>
  <CardContent>
    <div class="flex flex-col gap-4 text-sm">
      <p class="text-muted-foreground">{t('empty.intro')}</p>

      {#if problem}<p aria-live="polite" class="text-destructive-text">{problem}</p>{/if}
      {#if notice}<p aria-live="polite">{notice}</p>{/if}

      <div class="flex flex-col gap-2">
        <h2 class="font-semibold">{t('empty.saved')}</h2>
        {#if weights.saved.length === 0}
          <p class="text-muted-foreground">{t('empty.none')}</p>
        {:else}
          <ul class="flex flex-col gap-1">
            {#each weights.saved as entry (entry.id)}
              <li class="flex flex-wrap items-center gap-2">
                <span class="font-medium">{entry.label}</span>
                <span>{grams(entry.grams)}</span>
                <span class="text-muted-foreground">
                  {t('empty.weighed', { station: entry.station, at: formatDateTime(entry.at) })}
                </span>
                <Button variant="ghost" size="sm" onclick={() => void remove(entry)}>{t('empty.delete')}</Button>
              </li>
            {/each}
          </ul>
        {/if}
      </div>

      <div class="flex flex-col gap-2">
        <h2 class="font-semibold">{t('empty.presets')}</h2>
        <ul class="flex flex-col gap-1">
          {#each weights.presets as preset (preset.label)}
            <li class="flex flex-wrap items-center gap-2">
              <span class="font-medium">{preset.label}</span>
              <span>{grams(preset.grams)}</span>
              <Badge variant="secondary">{t('empty.option')}</Badge>
            </li>
          {/each}
        </ul>
        <p class="text-muted-foreground">{t('empty.presets_help')}</p>
      </div>
    </div>
  </CardContent>
</Card>
