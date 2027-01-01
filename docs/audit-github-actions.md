# Rodar as auditorias no GitHub Actions

`tools/audit` foi feito para rodar também em Linux. Para migrar: criar o environment com dois secrets, criar o label `proposed` e copiar o workflow abaixo para `.github/workflows/audit.yml` (por PR, que é do dono).

## Testar na sua máquina antes

```
tools/audit --dry-run qa          # sessão real; nada é criado, o resultado fica no log
tools/audit --dry-run --force qa  # repete mesmo com o main sem mudança
tools/audit qa                    # cria as issues `proposed`
```

Papéis: `qa`, `security`, `lead`, `agent`. O desenvolvedor é o `tools/queue`. Os logs ficam em `.git/audit-logs/`. A auditoria lê o `origin/main`: um papel novo só funciona depois do merge.

## Environment e secrets (Settings > Environments)

Crie o environment `audit`, em "Deployment branches and tags" escolha "Selected branches and tags" com apenas `main`, e cadastre os dois secrets **nele**. Não os cadastre como secrets do repositório: um workflow de qualquer branch os leria, e um `if:` no YAML não impede isso, porque o branch pode mudar o próprio YAML. Secrets de environment [só chegam a jobs que usam o environment](https://docs.github.com/en/actions/reference/workflows-and-actions/deployments-and-environments), e a regra de branch barra os demais.

- `CLAUDE_CODE_OAUTH_TOKEN`: gerado com `claude setup-token` (usa a sua assinatura).
- `AUDIT_GH_TOKEN`: um PAT **da sua conta**, classic, com os escopos `public_repo` e `project`. O `GITHUB_TOKEN` não serve: criaria as issues como bot, e o `tools/factory` ignora tudo que não é do dono. Fine-grained [não alcança um Project de usuário](https://docs.github.com/en/authentication/keeping-your-account-and-data-secure/managing-your-personal-access-tokens).

Esse PAT pode escrever em todos os seus repositórios públicos. A sessão do Claude só consegue rodar os comandos liberados pelo `tools/audit`, mas use um token só para isso, com validade curta.

## Workflow

```yaml
name: Audit

on:
  workflow_dispatch:
    inputs:
      role:
        type: choice
        options: [qa, security, lead, agent]
        default: qa
      dry_run:
        type: boolean
        default: true
      force:
        type: boolean
        default: false
  # Descomente depois de testar (horário em UTC). Os crons são os do passo "Role".
  # schedule:
  #   - cron: "0 12 * * 1" # qa
  #   - cron: "0 12 * * 2" # security
  #   - cron: "0 12 * * 3" # lead
  #   - cron: "0 12 * * 4" # agent

permissions:
  contents: read

# Uma auditoria por vez; a próxima espera.
concurrency:
  group: audit
  cancel-in-progress: false

jobs:
  audit:
    # Os secrets vivem neste environment, restrito ao main (seção acima).
    environment: audit
    runs-on: ubuntu-latest
    timeout-minutes: 75
    steps:
      - uses: actions/checkout@3d3c42e5aac5ba805825da76410c181273ba90b1 # v7.0.1
        with:
          persist-credentials: false

      - name: Role
        env:
          INPUT_ROLE: ${{ inputs.role }}
          CRON: ${{ github.event.schedule }}
        run: |
          role="$INPUT_ROLE"
          case "$CRON" in
            "0 12 * * 1") role=qa ;;
            "0 12 * * 2") role=security ;;
            "0 12 * * 3") role=lead ;;
            "0 12 * * 4") role=agent ;;
          esac
          echo "ROLE=$role" >> "$GITHUB_ENV"

      - name: Install Claude Code
        run: npm install -g @anthropic-ai/claude-code@2.1.358

      # Só o commit já auditado de cada papel; nunca os logs.
      - uses: actions/cache/restore@55cc8345863c7cc4c66a329aec7e433d2d1c52a9 # v6.1.0
        with:
          path: ${{ runner.temp }}/audit-state
          key: audit-state-${{ env.ROLE }}-${{ github.run_id }}
          restore-keys: audit-state-${{ env.ROLE }}-

      - name: Audit
        env:
          AUDIT_STATE_DIR: ${{ runner.temp }}/audit-state
          CLAUDE_CODE_OAUTH_TOKEN: ${{ secrets.CLAUDE_CODE_OAUTH_TOKEN }}
          GH_TOKEN: ${{ secrets.AUDIT_GH_TOKEN }}
          DRY_RUN: ${{ inputs.dry_run }}
          FORCE: ${{ inputs.force }}
        run: |
          args=()
          if [ "$DRY_RUN" = true ]; then args+=(--dry-run); fi
          if [ "$FORCE" = true ]; then args+=(--force); fi
          tools/audit "${args[@]}" "$ROLE"

      - uses: actions/cache/save@55cc8345863c7cc4c66a329aec7e433d2d1c52a9 # v6.1.0
        with:
          path: ${{ runner.temp }}/audit-state
          key: audit-state-${{ env.ROLE }}-${{ github.run_id }}

      # Repositório público: o log do job é público. O de `security` nunca sai.
      - name: Show the log
        if: ${{ !cancelled() && (failure() || inputs.dry_run) && env.ROLE != 'security' }}
        run: cat .git/audit-logs/*.log
```

## Observações

- Dry run e auditoria pulada não gravam commit novo: o passo de cache salva de novo o que foi restaurado (ou um diretório vazio).
- Um `dry_run` de `security` no Actions não mostra o resultado; teste esse papel na sua máquina.
- `agent` no runner não tem dados de `tools/factory usage` (os transcripts são locais): ele avalia só os arquivos. Para usar os dados, rode na sua máquina.
- O GitHub desliga `schedule` de repositório público após [60 dias sem atividade](https://docs.github.com/en/actions/using-workflows/events-that-trigger-workflows#schedule).
- Atualize a versão do Claude Code de propósito, não por `latest`.
- Ao adotar o schedule, remova os jobs locais: `tools/audit --uninstall <papel>`.
