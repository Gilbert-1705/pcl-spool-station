<!--
  Languages and skins for the stations: the built-in ones, and files people
  upload. English is the template for a new language.
-->
<script lang="ts">
  import { Badge, Button, Card, CardContent, CardHeader, CardTitle } from '@prusa/connect-ui';

  import {
    type Asset,
    type AssetKind,
    assetUrl,
    type Assets,
    deleteAsset,
    idOfFile,
    Refused,
    uploadAsset,
  } from '../api';
  import { heldHost } from '../host';

  const { looks, onchange }: { looks: Assets; onchange: () => Promise<void> } = $props();

  const host = heldHost();
  const t = host.t;

  let problem = $state('');
  let notice = $state('');

  const explain = (error: unknown): string => {
    if (error instanceof Refused && error.code) {
      return t(`error.${error.code}`, { detail: error.message });
    }

    return t('page.failed', { detail: String(error) });
  };

  const upload = async (kind: AssetKind, input: HTMLInputElement): Promise<void> => {
    const file = input.files?.[0];
    input.value = '';
    if (!file) return;

    problem = '';
    notice = '';
    try {
      const text = await file.text();
      const id = idOfFile(kind, text);
      if (!id) {
        problem = t('looks.no_id');

        return;
      }
      await uploadAsset(kind, id, text);
      notice = t('looks.uploaded', { name: file.name });
      await onchange();
    } catch (error) {
      problem = error instanceof SyntaxError ? t('looks.not_json') : explain(error);
    }
  };

  const remove = async (kind: AssetKind, asset: Asset): Promise<void> => {
    problem = '';
    notice = '';
    try {
      await deleteAsset(kind, asset.id);
      notice = t('looks.deleted', { name: asset.name });
      await onchange();
    } catch (error) {
      problem = explain(error);
    }
  };

  const swatchKeys = ['background', 'accent', 'secondary', 'text'];
</script>

<Card>
  <CardHeader>
    <CardTitle>{t('looks.title')}</CardTitle>
  </CardHeader>
  <CardContent>
    <div class="flex flex-col gap-4 text-sm">
      <p class="text-muted-foreground">{t('looks.intro')}</p>

      {#if problem}<p aria-live="polite" class="text-destructive-text">{problem}</p>{/if}
      {#if notice}<p aria-live="polite">{notice}</p>{/if}

      <div class="flex flex-col gap-2">
        <h2 class="font-semibold">{t('looks.languages')}</h2>
        <ul class="flex flex-col gap-1">
          {#each looks.languages as lang (lang.id)}
            <li class="flex flex-wrap items-center gap-2">
              <span class="font-medium">{lang.name}</span>
              <span class="text-muted-foreground">{lang.id}</span>
              {#if lang.total}
                <span class="text-muted-foreground">
                  {t('looks.translated', { done: lang.translated ?? 0, total: lang.total })}
                </span>
              {/if}
              {#if lang.builtin}<Badge variant="secondary">{t('looks.builtin')}</Badge>{/if}
              {#if lang.uploaded}<Badge variant="secondary">{t('looks.uploaded_badge')}</Badge>{/if}
              <a class="underline" href={assetUrl('languages', lang.id)} download={`${lang.id}.json`}>
                {t('looks.download')}
              </a>
              {#if lang.uploaded}
                <Button variant="ghost" size="sm" onclick={() => void remove('languages', lang)}>
                  {t('looks.delete')}
                </Button>
              {/if}
            </li>
          {/each}
        </ul>
        <label class="flex flex-wrap items-center gap-2">
          {t('looks.upload_language')}
          <input
            type="file"
            accept="application/json,.json"
            onchange={(event) => void upload('languages', event.currentTarget)}
          />
        </label>
        <p class="text-muted-foreground">{t('looks.language_help')}</p>
      </div>

      <div class="flex flex-col gap-2">
        <h2 class="font-semibold">{t('looks.skins')}</h2>
        <ul class="flex flex-col gap-1">
          {#each looks.skins as skin (skin.id)}
            <li class="flex flex-wrap items-center gap-2">
              <span class="flex overflow-hidden rounded-sm border border-border">
                {#each swatchKeys as key (key)}
                  <span class="size-4" style:background={skin.colors?.[key] ?? 'transparent'}></span>
                {/each}
              </span>
              <span class="font-medium">{skin.name}</span>
              <span class="text-muted-foreground">{skin.id}</span>
              {#if skin.builtin}<Badge variant="secondary">{t('looks.builtin')}</Badge>{/if}
              {#if skin.uploaded}<Badge variant="secondary">{t('looks.uploaded_badge')}</Badge>{/if}
              <a class="underline" href={assetUrl('skins', skin.id)} download={`${skin.id}.json`}>
                {t('looks.download')}
              </a>
              {#if skin.uploaded}
                <Button variant="ghost" size="sm" onclick={() => void remove('skins', skin)}>
                  {t('looks.delete')}
                </Button>
              {/if}
            </li>
          {/each}
        </ul>
        <label class="flex flex-wrap items-center gap-2">
          {t('looks.upload_skin')}
          <input type="file" accept="application/json,.json" onchange={(event) => void upload('skins', event.currentTarget)} />
        </label>
        <p class="text-muted-foreground">{t('looks.skin_help')}</p>
      </div>
    </div>
  </CardContent>
</Card>
