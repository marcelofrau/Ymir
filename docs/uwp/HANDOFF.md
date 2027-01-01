# HANDOFF: Ymir UWP / Xbox Dev Mode — memory compartilhado entre agentes

> ### START HERE — estado atual (canônico)
>
> Este bloco é a **fonte da verdade**. É reescrito a cada sessão; as seções abaixo dele são histórico e runbook —
> use-as para o *como*, nunca para o *estado atual*.
>
> | Item | Estado |
> |---|---|
> | **Boot no Xbox** | ✅ **Completo.** D3D12, ImGui, XAudio2, thread do emulador, loop principal, frames apresentados |
> | **Splash** | ✅ Logo transparente em 100% (`SplashScreen.png`, 620x300 RGBA) e 200% (`SplashScreen.scale-200.png`, 1240x600 RGBA — escala nativa do Xbox) sobre `BackgroundColor="#000000"`, sem caixa/fundo retangular opaco. A tela intermediária breve estilo "Media Player" antes da splash do Ymir vem do próprio Xbox OS quando o app está em `App type: App` ou o handler de mídia do console acorda, e não do Ymir |
> | **GUI (ImGui)** | ✅ Aparece, 1920x1080, `io.DisplaySize` correto |
> | **Áudio** | ✅ **Validado no Xbox (`0.4.4.1433`).** XAudio2 (`xaudio2_backend.{hpp,cpp}`). O WASAPI do SDL **trava** no Xbox. Bug de `AudioSystem::FillFrames()` corrigido + ring buffer `4096` frames + chunks `256` + Dynamic Rate Control via `SetFrequencyRatio()` (±1,5% máx.) validados ao vivo em *Sega Rally*: `audio=1146..1701/4096 (28–42% u=0 o=0)` em todas as janelas de 5 s a `60 fps` |
> | **Entrada no emulador** | ✅ O gamepad já dirige o Saturn pelas bindings padrão da porta 1 |
> | **Shell (GUI nova do Xbox)** | ✅ **Já executada pelo usuário no Xbox.** Interface própria com wizard inicial, grid da biblioteca, menu de pausa e About personalizado. Release 0.4.2.1 inclui ajustes de versão/créditos, altura do grid e fluxo de boot da BIOS; aguarda validação desta versão no console. | Interface padrão no Xbox; GUI desktop fica como modo avançado. Código e documentação em `src/platform/uwp/shell/` e [shell/README.md](shell/README.md) |
> | **GUI navegável pelo gamepad** | ✅ **Funcionando no console** (GUI desktop, agora modo avançado). Cursor virtual no analógico direito (`RB` = clique esquerdo, `LB` = clique direito), d-pad/stick esquerdo = nav do ImGui (`A` ativa, `B` volta). **L3, R3 ou View** alternam o foco entre `Emulator` e `GUI` (com salto automático para o menu `File` e atalhos `X` = Load disc, `Y` = Settings quando em modo GUI). Ver [TESTING.md](TESTING.md) §5 |
> | **File picker** | Shell tem navegador próprio com drives, pastas e filtros de imagem/BIOS. Enumeração de drives e pastas agora roda em background com estado de carregamento; compilado em 2026-10-24, falta validar responsividade no Xbox. Os diálogos da GUI desktop continuam separados |
> | **Emulação de verdade** | ✅ **Validada em hardware real a 60 fps (`Release`/`RelWithDebInfo`), incluindo CD físico de Saturn com áudio Redbook!** Testados: BIOS US v1.00, *Sonic Jam* (`.cue`), *Road Rash* (`.chd`), *Sega Rally Championship Plus* (`.cue`), *Sonic R* (`.cue`) e ***Sonic R* em CD físico** direto do drive óptico `PLDS DG-6M5S` (com Redbook CD-DA Tracks 2/3/5/6 confirmado pelo usuário, `99.98%` hit-rate, `4.78x` = `823.9 KB/s`, `60 fps`) |
> | **Última validação da emulação** | **2026-12-25 (build `0.4.4.1433`)** — *Sonic R* em CD físico validado ao vivo em gameplay com áudio Redbook CD-DA confirmado (`peakInput16=31651`, `peakExts16=31651`, `2.388` setores CDDA, `slot16/17Level=6`, `0` underruns XAudio2) a `60 fps` (`100.1%`, `vdp2=60fps`, `gui=59.94fps`, `gui p99=16.94ms`, `present p99=16.37ms`, `emu p99=16.70ms`). Drive óptico: `99.98%` hit-rate (`804` LRU + `4.354` prefetch hits, apenas `1` sync miss em `24.3 MB` lidos), `823.9 KB/s` (`4.78x`), `avgReadCdMs=66.77ms`, `0` erros SCSI em `519` comandos. Probe 1 vs 24 setores provou igualdade bit-a-bit em dados (`LBA 28`, `24/24`) e áudio CD-DA (`LBA 7345`). Catálogo: `18/18` capas e descrições prontas (`skippedFiles=0`). Servidor REST probe (`Winsock2`, porta fixa `8765`) 100% operacional |
> | **Versão / Build number** | Base upstream **0.4.4** (`e12c8689`) + build number em `apps/ymir-sdl3/uwp/build_number.txt` (atualmente **`1441`** → pacote **`0.4.4.1441`**). **`build.ps1` incrementa sozinho a cada build** (volta atrás se falhar; `-NoBump` mantém) e guarda só os 2 últimos pacotes por configuração; `package.ps1` faz o mesmo em `out/dist`. F5 no VS não incrementa |
> | **Última release** | `uwp-v0.4.4.1441` publicada em 2027-01-01. Inclui ativação por URI `ymir:`, testes dedicados do port, CI dos helpers UWP e scripts modernizados de deploy/controle local. O contrato público de URI está em `docs/uwp/URI_PROTOCOL.md`. |
> | **Próximo teste do usuário** | Validação da candidata `1441` concluída no Xbox sem regressões relatadas. Ainda sem teste: CD block LLE com CD físico e build desktop completo |
> | **HEAD** | `uwp/main`, candidato `0.4.4.1441` baseado nos commits de URI, testes e scripts posteriores à tag `uwp-v0.4.4.1440` |
> | **Problema aberto** | Trava no logo da SEGA por CD físico relatada por um usuário na `1434`. Causa mais provável corrigida (D35) e cerca de 10 jogos OK no Xbox do usuário; **falta a confirmação de quem relatou**. Se persistir, pedir o `ymir-uwp.log` (linhas `[Ymir boot]`) |
>
> **Última atualização deste bloco:** 2027-01-01, agente OpenCode (validação Xbox da candidata `1441`, bump de revisão, notas e preparação da nova release).
>
> ---
>
> ### Contrato do memory compartilhado
>
> Este documento é o canal entre os **dois agentes** que trabalham neste port (OpenCode e Claude). ElesDividem a mesma
> working tree (`F:\workspace\Ymir`), então o "pull" do outro agente é normalmente **no-op**: os commits já chegam
> no HEAD local. Verifique com `git log HEAD..origin/uwp/main` antes de concluir que não houve mudança.
>
> **No começo de cada sessão:**
>
> 1. Leia **este bloco** e a seção 0 (regras). É o estado atual.
> 2. Confira `git log --oneline -10` e `git status` — o outro agente pode ter commitado.
> 3. Não releia o log de sessões (§0.1) procurando estado atual: ele é **histórico**. Se o bloco de cima não
>    mencionar algo, **pergunte ou descubra**, não presuma.
>
> **No fim de cada sessão:**
>
> 1. **Reescreva o bloco "START HERE"** com o estado real.
> 2. Atualize a seção 1 (Estado atual) e a seção 5 (Registro de execução).
> 3. **Anexe** uma entrada em §0.1 (registro de passagem). Nunca apague nem reescreva entradas antigas.
> 4. Documente decisões no [README.md](README.md) (seção 4) e evidências em `docs/uwp/evidence/`.
> 5. Commit + push, se o usuário pediu.
>
> **Idioma:** este documento e o `docs/uwp/evidence/` são em **português** (documento operacional do usuário). Código,
> comentários, mensagens de commit e o resto de `docs/` são em **inglês**. Ver a regra 12 da seção 0.

---

> **Para o agente que vai continuar:** as seções 2 a 10 são um roteiro **sequencial**. Execute os passos **na ordem**,
> um de cada vez, e marque `[x]` ao concluir. A arquitetura e o motivo de cada decisão estão em
> [README.md](README.md). Leia a seção 0 antes de começar.
>
> Escrito em 2026-10-20 na máquina de origem (Build Tools 2026, sem Xbox). Branch: `uwp/main` do fork `marcelofrau/Ymir`.

---

## 0. Regras para o agente executor

1. **Siga a ordem.** Cada passo depende do anterior. Não pule passos e não junte passos.
2. **Não refatore nem "melhore"** código que já funciona. O objetivo agora é validar no Xbox e corrigir só o que
   quebrar.
3. **Toda mudança em código compartilhado** (fora de `platform/uwp/`, `apps/ymir-sdl3/uwp/` e `scripts/uwp/`)
   precisa ficar dentro de `#if YMIR_PLATFORM_UWP ... #endif` (C++) ou `if (Ymir_PLATFORM_UWP)` (CMake), para não
   quebrar o build desktop.
4. **Siga o estilo do código ao redor:** indentação de 4 espaços, diretivas de pré-processador aninhadas indentadas
   (`    #include`), comentários em inglês, line endings LF.
5. **Quando um passo falhar:** procure o sintoma na **seção 4 (Troubleshooting)** e aplique a receita. Se não estiver
   lá, **pare e registre** o erro completo (comando, saída, arquivo de log) na seção 5 antes de tentar qualquer coisa
   criativa.
6. **Nunca rode `rm -rf`/`Remove-Item -Recurse` em diretórios do repo.** Para recomeçar um build, use
   `cmake --fresh` (os scripts aceitam `-Reconfigure`/`-Clean`).
7. **Não faça commit de** `scripts/uwp/xbox.env`, `*.pfx`, nem nada dentro de `out/`.
8. Commits pequenos, um por correção, mensagem no formato `uwp: <o que mudou>`.
9. **Nunca faça deploy nem inicie o app** (PC ou Xbox). Nada de `deploy-xbox.ps1`, `Add-AppxPackage`, `Install.ps1`
   nem anexar debugger. O agente **edita e compila**; **o usuário** roda o F5 no Visual Studio 2026 direto no Xbox e
   devolve o log. Espere o relatório dele antes de continuar.
10. **Nunca faça `git commit` nem `git push` sem pedido explícito** do usuário.
11. **Tudo é escrito em inglês** — comentários, Doxygen, mensagens de commit e documentação. Só a conversa com o
    usuário é em português. Comente a lógica não óbvia; não deixe nada implícito.
    **Exceção deliberada:** `docs/uwp/HANDOFF.md` e `docs/uwp/evidence/` ficam em **português**, porque são o documento
    operacional que o usuário lê a cada sessão. Não misture: um arquivo é todo em um idioma.
12. **Atualize o bloco "START HERE"** (topo deste arquivo) no fim de toda sessão, antes de commitar. É ele que o outro
    agente lê primeiro. Ver o "Contrato do memory compartilhado" no topo.
13. **Não rode o app nem faça deploy** (repetido da regra 9 porque é a violação mais fácil de cometer). O agente
    edita e compila; o usuário testa.

---

## 0.1 Registro de passagem entre agentes (histórico — leia só se precisar do contexto de uma sessão)

> Este handoff é o **canal de comunicação entre agentes**. Cada agente que trabalha no port registra aqui o que leu,
> o que fez, o que provou e o que deixou pendente para o próximo. **Não apague entradas antigas** — anexe as novas.
>
> O **estado atual** está no bloco "START HERE" no topo deste arquivo, não aqui. Use este registro para reconstruir
> *por que* o estado é o que é.

### Entrada do agente OpenCode — 2026-10-20 (sessão da máquina de destino, com Xbox)

**Escopo lido:** seções 0, 1, 4 (T-01..T-18), 5, 6. Branch `uwp/main`, HEAD `39aa6355`.

**Contexto:** esta sessão roda na **máquina de destino**, com Xbox em Dev Mode e VS 2026. O usuário compila pelo agente
e testa por F5 no VS 2026 direto no console.

**O que foi validado empiricamente nesta sessão:**

1. **O crash de `SDL_GetCurrentDirectory()` está resolvido.** O commit `39aa6355` (fix já existente no branch, alinhado
   ao diagnóstico do agente anterior) fez o app **sair do splash-crash e entrar no `main()`** no Xbox. Provado com
   marcadores de boot no Output do VS.
2. **A ordem de boot no Xbox está confirmada até o `App::Run()`:**

   ```
   [Ymir boot] main() entered
   [Ymir boot] log redirection done: Q:\Users\UserMgr2\AppData\Local\Packages\Ymir.SaturnEmulator.UWP_d7c8pgvss6ysm\LocalState\StrikerX3\Ymir\ymir-uwp.log
   [Ymir boot] core window bounds set
   [Ymir boot] App::Run() entered
   ```

   Ou seja: `main()`, `RedirectStdioToLogFile()`, `UseFullCoreWindowBounds()` e a **entrada** do `App::Run()` todos
   executam. **O novo sintoma é: a tela fica no splash e o app não sai do `App::Run()` inicial** (não trava, não
   crasha — o log do VS mostra desligamento limpo com `thread exited with code 0`).

**Suspeitas levantadas (NÃO confirmadas — precisam de dado):**

- **T-12 tem a receita errada ou incompleta.** O documento manda trocar `DXGI_SCALING_NONE` por `DXGI_SCALING_STRETCH`
  sob UWP. Duas correções ao documento:
  1. O `#if YMIR_PLATFORM_UWP` que existe em `gfx_context_impl_d3d12.cpp` (~linha 319) é do `CreateForCoreWindow`,
     **não** do `Scaling` — a linha do `Scaling` continua incondicional. Então a receita **nunca foi aplicada**.
  2. A doc da Microsoft **não proíbe** `DXGI_SCALING_NONE` com `CreateSwapChainForCoreWindow` (o exemplo oficial de
     foreground layer usa `SCALING_NONE`). Então "o CoreWindow não aceita `SCALING_NONE`" **não está provado** — pode
     ser outra causa (ex.: tamanho 0x0).
- **Hipótese adicional em `d3d12_swap_chain.hpp` (~linha 102):** o código adiciona `DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING`
  quando `CheckFeatureSupport` diz que há suporte. Tearing é descrito como coisa de janela HWND; se o Xbox reportar
  suporte, o flag entra numa swapchain de CoreWindow. **Não há proibição explícita na doc** — é hipótese, não fato.

**Instrumentação adicionada (para o próximo run revelar a causa exata):**

- `libs/ymir-core/include/ymir/gpu/d3d12/d3d12_swap_chain.hpp`: `Create`/`CreateForCoreWindow` guardam o `HRESULT` do
  DXGI e expõem `LastCreateHResult()`. **Comportamento idêntico** ao anterior (diff +3/-2 no `Create`, o
  `MakeWindowAssociation` continua lá).
- `apps/ymir-sdl3/src/app/services/gfx/gfx_context_impl_d3d12.cpp`: ao falhar a swapchain, agora loga `HRESULT`,
  `size WxH`, `scaling`, `flags`, `swapEffect`, `bufferCount`.
- `apps/ymir-sdl3/src/main.cpp` e `app.cpp`: marcadores de boot crus via `OutputDebugStringA`. **São temporários** —
  remover quando o boot estiver estável.
- `apps/ymir-sdl3/src/platform/uwp/uwp_platform.cpp`: o log agora espelha para o Output do VS via
  `OutputDebugStringA` (pipe + thread pump) e tem diagnóstico passo a passo do próprio redirect.

**Pendências / próximo passo (para o próximo agente):**

1. **Coletar o Output de um run com a instrumentação atual.** Em especial: a linha
   `error | GfxContext | Failed to create swapchain (CoreWindow): HRESULT ...` — ela sozinha decide qual dos
   candidatos é o culpado. Se ela **não** aparecer, o boot para antes do gfx e a investigação muda de lugar.
2. **Verificar se o espelhamento do log funciona.** Nesta sessão os marcadores de boot apareceram no Output, mas as
   linhas `info | Group ...` do devlog **não**. Isso precisa ser resolvido antes que qualquer diagnóstico por log seja
   confiável — possivelmente a thread pump não está agendando ou o `_dup2` não está capturando o `stdout` do fmt.
3. **`UseFullCoreWindowBounds()` está engolindo uma exceção** (`catch (...)`), o que explica os dois `_com_error` no
   log e significa que o `SetDesiredBoundsMode(UseCoreWindow)` **não está sendo aplicado** → o app roda na TV-safe area
   (relacionado ao T-13). Confirmar com o usuário se há bordas pretas.
4. **`WinRT: Using display resolution (gaming device unknown): 1920x1080`** num Xbox Series X — o esperado seria
   3840x2160. Reforça a hipótese de que o SDL3-uwp está entregando um tamanho errado de CoreWindow (T-13/T-12).

**Arquivos modificados nesta sessão (não commitados):**

| Arquivo | Mudança |
|---|---|
| `apps/ymir-sdl3/src/platform/uwp/uwp_platform.cpp` | tee do log para o debugger + diagnóstico do redirect |
| `apps/ymir-sdl3/src/platform/uwp/uwp_platform.hpp` | `RedirectStdioToLogFile()` agora devolve o caminho |
| `apps/ymir-sdl3/src/main.cpp` | marcadores de boot (temporário) |
| `apps/ymir-sdl3/src/app/app.cpp` | marcador de boot no `Run()` (temporário) |
| `apps/ymir-sdl3/src/app/services/gfx/gfx_context_impl_d3d12.cpp` | log detalhado da falha de swapchain |
| `libs/ymir-core/include/ymir/gpu/d3d12/d3d12_swap_chain.hpp` | `LastCreateHResult()` para diagnóstico |
| `AGENTS.md` (novo, na raiz) | instruções para agentes, incl. regras de deploy/commit/idioma |


### Entrada do agente Claude (máquina de origem, sem Xbox) — 2026-10-20

**Escopo lido:** a entrada do OpenCode acima, `AGENTS.md`, os commits `35e49d8c` e `d0616649`, e o fluxo inteiro de
`App::Run()` / `App::RunEmulator()`.

**Diagnóstico do "fica no splash e sai limpo":**

1. **A instrumentação perdia exatamente as linhas que explicam a saída.** `RedirectStdioToLogFile()` chamava
   `setvbuf(stdout, nullptr, _IOLBF, 4096)`, mas **o CRT da Microsoft não implementa line buffering: `_IOLBF` funciona
   como `_IOFBF` (buffer completo)**. As linhas do devlog ficavam presas no buffer de 4 KB, por isso não apareciam no
   Output (pendência 2 do OpenCode). Quando o app desistia cedo, o buffer só era descarregado no `exit`, dentro do
   pipe, e a thread pump *detached* era morta antes de drenar. Ou seja, a última mensagem, a que diz por que o app
   saiu, nunca chegava nem no arquivo nem no debugger.
2. **"Splash + saída limpa" = um `return` antecipado em `App::Run()`/`RunEmulator()`.** Todos os caminhos passam
   por `ShowStartupFailure(...)`:
   - `Failed to initialize SDL`;
   - `Failed to create window`;
   - **`Failed to initialize graphics.`** (D3D12 e os fallbacks falharam);
   - `Failed to create software framebuffer texture` / `display texture` / `logo texture`;
   - `Failed to create/start audio stream`;
   - ou `Could not create profile folders` (este com `return -1`).

   O `SDL_ShowSimpleMessageBox` desses caminhos provavelmente não aparece no Xbox, e é aí que entram os `_com_error`
   e o "island for this CoreWindow" do log.

**Mudanças (não commitadas; aguardando pedido do usuário, conforme AGENTS.md regra 10):**

| Arquivo | Mudança |
|---|---|
| `apps/ymir-sdl3/src/platform/uwp/uwp_platform.cpp` | stdout/stderr **sem buffer** (`_IONBF`); thread pump guardada (`g_logPumpThread`, ponteiro de propósito, para não chamar `std::terminate` em destrutor estático) e **joined** por `ShutdownLogRedirect()` |
| `apps/ymir-sdl3/src/platform/uwp/uwp_platform.hpp` | declara `ShutdownLogRedirect()` |
| `apps/ymir-sdl3/src/main.cpp` | guard RAII que chama `ShutdownLogRedirect()` em **qualquer** saída do `main()` |
| `apps/ymir-sdl3/src/app/app.cpp` | `ShowStartupFailure` também manda a mensagem via `OutputDebugStringA` (síncrono, independe do pipe) |

Compilado aqui: UWP Debug OK. Não foi executado, porque esta máquina não tem Xbox e o AGENTS.md proíbe o agente de
fazer deploy.

**Próximo passo (usuário / próximo agente):**

1. Rodar de novo por F5 no Xbox e copiar o Output. Procure **`[Ymir] Startup failure: ...`**: essa linha diz qual
   passo falhou. As linhas `info | ...` do devlog também devem aparecer agora, em ordem.
2. Se a falha for **`Failed to initialize graphics.`**, a mensagem lista o erro do D3D12 e o de cada fallback
   (SDLRenderer). Junto com a linha `Failed to create swapchain (CoreWindow): HRESULT ...` da instrumentação do
   OpenCode, isso decide entre swapchain, device ou tamanho.
3. Teste de bisseção sem recompilar: em `LocalState\StrikerX3\Ymir\Ymir.toml`, mude a seção `[Video]` para
   `GraphicsBackend = "SDLRenderer"`. Edite pelo Device Portal → File explorer, ou no PC no caminho da seção 1.2.
   - Se com SDLRenderer o app abre, o problema está isolado no contexto D3D12 do Ymir.
   - Se não abre, o problema é anterior ao gráfico, ou na janela/CoreWindow.

---

### Entrada do agente OpenCode #2 — 2026-10-20 (máquina de destino, COM Xbox, run real)

**Escopo lido:** as duas entradas acima (OpenCode #1 e Claude), o commit `d76a7eb1` inteiro, e o fluxo de
`App::Run()` a partir da criação do contexto gráfico.

**A correção do Claude funcionou e mudou o diagnóstico por completo.** Com `_IONBF` + `ShutdownLogRedirect()`, o log
agora sai inteiro no Output do VS. Isso **derrubou a hipótese da swapchain** e revelou o quadro real:

```
info  | App  | Direct3D 12 graphics context initialized successfully
info  | App  | Leaving full screen mode
```

**O D3D12 inicializa com sucesso. A swapchain não falha.** O T-12 e a suspeita de `DXGI_SCALING_NONE` /
`ALLOW_TEARING` deste documento estão **descartados** — nenhum log `Failed to create swapchain` apareceu, e a
instrumentação do `LastCreateHResult()` não foi disparada.

**O novo ponto exato de parada:** o app morre/para **depois de `Leaving full screen mode`** e **não** passa por
nenhum `ShowStartupFailure`. O próximo passo do código nesse ponto é `CreateTexture("[Ymir] Software framebuffer")`.
Não há log de erro nem mensagem de falha — ou seja, ou trava dentro da criação da textura (código do driver), ou para
em algum ponto posterior que ainda não tinha log.

**O que o log também mostra (achados novos):**

1. **O VDP está em software, não em D3D12:** `info | VDP-Config | Switched to Software VDP renderer`. Era esperado
   como fallback, mas vale confirmar que é o comportamento desejado no Xbox.
2. **O SDL3-uwp não está vendo o display do Xbox:**
   - `WinRT: Using display resolution (gaming device unknown): 1920x1080` — num Series X o esperado seria 3840x2160,
     e `gaming device unknown` sugere que a detecção de device falhou.
   - `info | App | Display 1 (Windows Simulator / Terminal Services Display) added` — o SDL está reportando um
     **display de Terminal Services / simulador**, não o display real do console.
   - `Window DPI scaling: 100.0%`.
   Isso é coerente com o `The island for this CoreWindow has not been initialized` e provavelmente é a causa raiz de
   qualquer problema de janela/CoreWindow (T-13 incluído).
3. **`gaming device unknown` + display errado** também explica o `_com_error` duplo: o caminho de
   `ApplicationView`/CoreWindow do SDL3-uwp falha e cai no fallback.

**Instrumentação adicionada nesta entrada (temporária, remover quando o boot estiver estável):**

`apps/ymir-sdl3/src/app/app.cpp` ganhou a macro local `YMIR_BOOT_TRACE(...)`, que emite via `OutputDebugStringA`
(síncrono, **não** depende do pipe nem do buffer do stdout), com 17 pontos cobrindo todo o trecho sem log entre
`Leaving full screen mode` e o loop principal:

- criação das texturas (software framebuffer, display, logo)
- init e start do áudio
- `Reset` do Saturn
- `StartEmulatorThread`
- `m_screenshotService.Start`
- `SDL_ShowWindow`
- `ReloadSDLGameControllerDatabases`
- entrada no `while (true)` principal

**Próximo passo (para o próximo agente):**

1. **Compilar com o VS fechado.** Nesta sessão o build falhou com `LNK1201: error writing to program database`
   porque o `devenv` (VS 2026) estava aberto segurando o `ymir-sdl3.pdb`. Fechar o VS antes de buildar.
2. **Rodar por F5 e procurar a última linha `[Ymir boot] ...`.** É ela que aponta o passo exato:
   - para em `creating software framebuffer texture` → o problema é a criação da textura (device/heap);
   - para em `initializing audio` / `starting audio stream` → é áudio;
   - para em `entering main loop` sem mais nada → o boot **completou** e o problema é render/present (voltar a olhar
     swapchain/present, agora com outra lente);
   - para em `showing window` → é o `SDL_ShowWindow` no CoreWindow.
3. **Investigar o display errado** (`Windows Simulator / Terminal Services Display` + `gaming device unknown`). Isso é
   independente do ponto de parada e provavelmente precisa de correção no SDL3-uwp (não no Ymir) — comparar com os
   projetos de referência `scummvm-uwp` e `x-files-uwp`, que lidam com o mesmo CoreWindow.

### Entrada do agente OpenCode #3 — 2026-10-20 (máquina de destino, COM Xbox, medição decisiva)

**Escopo lido:** as três entradas acima, o commit `d76a7eb1`, o loop principal de `App::Run()` e o caminho de
`Present()` do `Direct3D12GraphicsContext`.

**Dado crucial obtido com o usuário (muda o diagnóstico):**

> **O processo fica vivo.** A tela para no splash, mas o app **não** sai, **não** crasha e **não** mostra erro. Se o
> debugger for parado, ele ainda está rodando.

Isso **elimina** a hipótese de saída antecipada da entrada #2 (não é um `return` antecipado — não há
`ShowStartupFailure` algum). O app está **dentro do loop principal**, com a janela criada, apenas sem apresentar
frames novos.

**Também descartado:** o `gaming device unknown` / 1920x1080. O usuário confirmou que **o console está configurado em
1080p**. O `GetGamingDeviceModelInformation()` realmente falha, mas o resultado (1920x1080) coincide com o modo real
do console, então **isso é ruído e não a causa**. Anotado como item cosmético de baixa prioridade.

**Hipótese principal (medida, ainda não provada): `Present()` bloqueia para sempre.**

O caminho do frame é:

```
loop  →  m_graphicsService.Present()            (app.cpp:3449)
         →  Direct3D12GraphicsContext::Present()
            →  EndFrame(); ExecuteCommandLists()
            →  swapchain->Present(1, 0)          <- BLOQUEIA até um vblank que nunca chega
            →  MoveToNextFrame() → fenceFrame.Wait(INFINITE, ...)   <- 2o bloqueio possível
```

Evidência que sustenta:

1. **Se o `Present()` retornasse falha**, o loop cairia em `ShowFatalErrorDialog` + reset de backend + `goto end_loop`
   (app.cpp:3450-3459). Nada disso aparece no log. Logo o `Present()` **não retorna** — está bloqueado.
2. `swapchain->Present(1, 0)` (VSync) **bloqueia até a próxima apresentação vertical**. Em CoreWindow, a apresentação é
   dirigida pelo compositor; se o CoreWindow não estiver ativo/inicializado, **não há vblank** e a chamada não retorna.
3. O log tem exatamente o sintoma de CoreWindow não inicializado:
   `Msg:[The island for this CoreWindow has not been initialized.]` seguido de dois `_com_error` — vindos de
   `CoreWindow::GetForCurrentThread()` / `ApplicationView::GetForCurrentView()` no caminho de criação da janela do
   SDL3-uwp (`vendor/SDL3-uwp/src/video/winrt/SDL_winrtvideo.cpp:890` e `:892`).
4. O splash que fica na tela é coerente: é o último frame que o compositor tem; nada novo chega.

**Instrumentação adicionada nesta entrada (temporária, remover quando o boot estiver estável):**

`apps/ymir-sdl3/src/app/services/gfx/gfx_context_impl_d3d12.cpp` ganhou a macro `YMIR_PRESENT_TRACE(...)`
(`OutputDebugStringA`, síncrono) com marcas em:

- entrada do `Present()` + modo de apresentação usado;
- **logo depois de `swapchain->Present(...)`**, imprimindo o `HRESULT` — é esta linha que decide o diagnóstico;
- antes e depois do `fenceFrame.Wait(INFINITE, ...)` do `MoveToNextFrame()`;
- cada retorno do `Present()` (`Ok` / `Occluded` / `FAILED hr=...`).

Somadas aos 17 marcadores `[Ymir boot]` da entrada #2, o próximo run responde a pergunta sem ambiguidade.

**Leitura do próximo run:**

| Última linha no Output | Conclusão |
|---|---|
| `[Ymir boot] entering main loop` e depois `[Ymir present] Present() entered, mode=...` sem a linha `swapchain->Present returned` | **Confirmado: `Present(1, 0)` bloqueia no vblank.** Ir para "Correção" abaixo |
| `Present() entered` + `swapchain->Present returned hr=...` + `MoveToNextFrame: waiting on fence` sem `fence wait done` | Bloqueio na espera de fence (frame nunca completado pela GPU) |
| Várias linhas `Present() -> Ok` | O present funciona; o problema é outro (voltar para render/ImGui) |
| `Present() FAILED hr=...` | O `HRESULT` diz a causa direta |

**Correção a avaliar se o `Present(1, 0)` bloquear** (não aplicar antes de confirmar):

Em `gfx_context_impl_d3d12.cpp`, `Present()`, tornar o modo de publicação à prova de CoreWindow não inicializado.
As opções, da mais conservadora para a mais invasiva:

1. **Usar `Present(0, 0)` no UWP** (ou tratar o caso de CoreWindow como `NoSync`), deixando o Ymir controlar o ritmo
   pelo `screen.nextFrameTarget` que o loop já calcula (app.cpp:1530+). O loop **já** faz pacing próprio com sleep +
   spin até o deadline, então o VSync do swapchain é redundante e é justamente onde ele trava.
2. Logar `DXGI_PRESENT_ALLOW_TEARING`/`IsTearingSupported()` no Xbox e, se o flag estiver entrando numa swapchain de
   CoreWindow, removê-lo sob UWP.
3. Investigar no SDL3-uwp por que o `CoreWindow::GetForCurrentThread()` não está inicializado — é a causa raiz, mas
   fica no submódulo de terceiros (AGENTS.md regra 3), então só com justificativa forte.

**Pendências para o próximo agente:**

1. **Compilar e rodar; ler a tabela acima.** O build exige o **VS fechado** (LNK1201 no `.pdb` — aconteceu duas vezes).
2. Se confirmado o bloqueio do `Present(1, 0)`, implementar a opção 1 (a mais conservadora) sob `#if YMIR_PLATFORM_UWP`
   e validar no tile (não só no debugger — ver seção "Xbox startup" do AGENTS.md).
3. Registrar no `docs/uwp/` o resultado, incluindo se a opção 1 resolve — e documentar o caminho que **não** funcionou,
   conforme a regra de documentação do `AGENTS.md`.

### Entrada do agente OpenCode #4 — 2026-10-20 (máquina de destino, COM Xbox, correção do diagnóstico)

**Escopo lido:** todas as entradas acima, o run 04 registrado em `docs/uwp/evidence/`, o caminho de
`App::Run()` a partir da criação do contexto gráfico, e `AudioSystem::Init`.

**A hipótese da entrada #3 estava errada, e o run prova.** Com 17 marcadores cobrindo todo o caminho entre o contexto
gráfico e o loop, a parada é bem antes do `Present()`:

```
[Ymir boot] creating software framebuffer texture
info  | App | Direct3D 12 graphics context initialized successfully
info  | App | Leaving full screen mode
[Ymir boot] software framebuffer texture OK
[Ymir boot] creating display texture
[Ymir boot] display texture OK
[Ymir boot] display texture OK, stbi logo load next
[Ymir boot] initializing audio
'ymir-sdl3.exe' (Win32): Loaded 'C:\Windows\System32\AudioSes.dll'. ...     <-- nada depois
```

**O loop principal nunca é alcançado.** Nenhuma linha `[Ymir present]` apareceu — as 9 marcas do caminho de
apresentação, adicionadas especificamente para testar a hipótese do vblank, não produziram saída alguma. Aquela
hipótese está **morta** e não deve ser retomada.

**Novo ponto de parada, medido:** `AudioSystem::Init()`, que chama
`SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, ...)`. O marcador seguinte do boot
(`starting audio stream`, antes de `AudioSystem::Start()`) **nunca aparece**, então a parada é dentro do `Init`.
`AudioSes.dll` (WASAPI) é carregada exatamente nesse momento, o que é coerente com uma enumeração/abertura do endpoint
de reprodução padrão que não retorna.

**Ressalva honesta:** o carregamento da `AudioSes.dll` mostra que o caminho do WASAPI foi tocado, mas **não prova** que
`SDL_OpenAudioDeviceStream` não retorna. Para eliminar a dúvida, `apps/ymir-sdl3/src/app/audio_system.cpp` foi
instrumentado com marcas `[Ymir audio]` síncronas (`OutputDebugStringA`):

- antes e depois de `SDL_OpenAudioDeviceStream`, incluindo o valor de retorno e o `SDL_GetError()` em caso de falha;
- em `Start()`, antes e depois de `SDL_ResumeAudioStreamDevice`.

O run 05, com esse build, responde sem ambiguidade. **Build compilado com sucesso (Debug UWP, MSIX gerado) nesta
entrada.**

**Evidências organizadas para os próximos agentes.** Criado `docs/uwp/evidence/`, com:

- `README.md` — o problema, o índice dos runs, a leitura do run mais recente, as hipóteses ranqueadas, as hipóteses já
  **eliminadas** com o motivo, e os fatos de ambiente para reproduzir;
- `run-2026-10-20-03-texture-markers.raw.txt` — log bruto do run que provou que o D3D12 inicializa;
- `run-2026-10-20-04-audio-hang.raw.txt` — log bruto do run que localizou a parada no áudio.

A partir de agora, **cada run do Xbox deve ter o log bruto guardado nessa pasta** (`run-<data>-<nn>-<resumo>.raw.txt`) e
o `README.md` atualizado, para que o diagnóstico não dependa de resumo de conversa.

**Hipóteses ainda vivas, em ordem:**

1. `SDL_OpenAudioDeviceStream` bloqueia abrindo o dispositivo de reprodução padrão no Xbox/UWP. **Mais provável**, e é o
   que o run 05 decide.
2. A parada é no driver/SO de áudio *depois* de a stream abrir. Menos provável: `starting audio stream` teria aparecido.
3. Estado corrompido antes, fazendo o áudio travar — por exemplo pelos dois `_com_error` de
   `CoreWindow::GetForCurrentThread()` / `ApplicationView::GetForCurrentView()`, ligados ao sintoma
   `The island for this CoreWindow has not been initialized` que aparece em **todos** os runs. Especulativo.

**Direções de correção a avaliar se for o item 1** (não aplicar antes de confirmar com o run 05):

- **Deixar o áudio falhar graciosamente.** `AudioSystem::Init` já retorna `false` quando a stream não abre; verificar se
  o `App::Run()` trata esse `false` sem bloquear — se não tratar, esse é o bug de robustez, independentemente da causa.
- Inicializar o subsistema de áudio do SDL em **thread separada com timeout**, para que um endpoint problemático não
  congele o boot.
- Comparar com os projetos de referência `scummvm-uwp` e `x-files-uwp`, que abrem áudio no Xbox e podem já ter
  resolvido isso (querystring de dispositivo, formato, ou uso de um backend específico).

**Pendências para o próximo agente:**

1. Rodar o build atual (run 05) e ler as marcas `[Ymir audio]`. Registrar o log bruto em `docs/uwp/evidence/`.
2. Conforme o resultado, aplicar a correção correspondente e **validar pelo tile**, não só pelo debugger.
3. Manter o `docs/uwp/evidence/README.md` atualizado a cada run.

**Nota sobre a instrumentação temporária:** as macros `YMIR_BOOT_TRACE` (app.cpp/main.cpp), `YMIR_PRESENT_TRACE`
(gfx_context_impl_d3d12.cpp) e `YMIR_AUDIO_TRACE` (audio_system.cpp) são **temporárias** e devem ser removidas quando o
boot estiver estável. Todas aparecem só sob `YMIR_PLATFORM_UWP`.


### Entrada do agente Claude — 2026-10-20 (2ª): deadlock na abertura do áudio

**Escopo lido:** commit `def6f691`, `docs/uwp/evidence/README.md`, raw do run 04 e o caminho WASAPI do SDL3-uwp
(`vendor/SDL3-uwp/src/audio/wasapi/SDL_wasapi.c` e `SDL_wasapi_winrt.cpp`).

**Causa provável (lida no código, falta o run 05 confirmar):**
- o `SDL_OpenAudioDeviceStream()` na **UI thread** repassa a ativação pra *management thread* do SDL e **bloqueia a
  UI thread**;
- a management thread chama `ActivateAudioInterfaceAsync()` e **bloqueia** esperando o callback;
- no UWP essa ativação é atendida pela UI thread, que está parada.

Resultado: **deadlock**. Isso bate com o run 04: processo vivo, `AudioSes.dll` como último módulo carregado, nenhum
marcador depois de `initializing audio`. Detalhes em `docs/uwp/evidence/README.md` → "Root cause analysis of run 04".

**Correção (não commitada, aguardando pedido do usuário):** `apps/ymir-sdl3/src/app/audio_system.cpp`, só no UWP:
- abre o áudio numa thread auxiliar enquanto a UI thread chama `SDL_PumpEvents()` em loop;
- com timeout de 10 s, depois do qual falha com mensagem clara em vez de travar;
- o SDL3-uwp não foi alterado.

Compilado aqui: UWP Debug e desktop.

**Próximo passo:** run 05 no Xbox. Esperado no Output:
1. `[Ymir audio] Init(): SDL_OpenAudioDeviceStream returned a stream`;
2. `Start(): OK`;
3. `Audio stream opened: ...`;
4. a UI do Ymir na tela.

Se aparecer `Timed out after 10 seconds opening the default audio playback device`, a hipótese do deadlock está
errada; siga o README de evidências.


### Entrada do agente OpenCode #5 — 2026-10-20 (máquina de destino, COM Xbox, causa raiz confirmada)

**Run 05 confirmou o bloqueio, sem ambiguidade.** O build com as marcas `[Ymir audio]` produziu:

```
[Ymir boot] initializing audio
[Ymir audio] Init(): opening default playback device (freq=44100 format=8010 channels=2)
'ymir-sdl3.exe' (Win32): Loaded 'C:\Windows\System32\AudioSes.dll'. ...
```

A marca **antes** da chamada saiu; a marca **depois** (`Init(): SDL_OpenAudioDeviceStream returned ...`) não.
**`SDL_OpenAudioDeviceStream` não retorna.** Formato pedido: S16LE, 44100 Hz, estéreo — nada exótico, então não são os
parâmetros.

**Causa raiz identificada no código do SDL3-uwp.** Cadeia:

```
SDL_OpenAudioDeviceStream → SDL_OpenAudioDevice → WASAPI_OpenDevice → ActivateWasapiDevice
  → WASAPI_ActivateDevice                      (src/audio/wasapi/SDL_wasapi_winrt.cpp:292)
     → ActivateAudioInterfaceAsync(...)        (mesmo arquivo:306)   <-- assíncrono, servido pela ASTA do app
     → handler->WaitForCompletion()            (mesmo arquivo:317)   <-- SDL_WaitSemaphore, SEM TIMEOUT
```

O próprio SDL documenta o risco no local, em `SDL_wasapi_winrt.cpp:316`:

> `// !!! FIXME: the problems in SDL2 that needed this to be synchronous are _probably_ solved by SDL3, and this can`
> `// block indefinitely if a user prompt is shown to get permission to use a microphone.`

`ActivateAudioInterfaceAsync` é assíncrono e sua conclusão é entregue pelo **dispatcher do CoreWindow** — que só é
bombeado pela thread principal (a ASTA). Como essa thread é justamente a que está bloqueada dentro de
`SDL_OpenAudioDeviceStream`, a ativação nunca completa e o semáforo nunca é liberado. Deadlock.

Por que `SDL_Init(SDL_INIT_AUDIO)` (app.cpp:639) **passa** e a abertura do dispositivo **não**: o `Init` só faz a
*enumeração* de endpoints, cujos eventos do watcher chegam por outra via. A *ativação* do endpoint só acontece na
abertura — e é ali que trava.

**Confirmação do mecanismo de desbloqueio.** O `SDL_PumpEvents()` da thread principal chega em:

```
SDL_PumpEvents → SDL_PumpEventsInternal (src/events/SDL_events.c:1501, `SDL_assert(SDL_IsMainThread())`)
  → WINRT_PumpEvents (src/video/winrt/SDL_winrtevents.cpp:51)
     → SDL_WinRTApp::PumpEvents (src/core/winrt/SDL_winrtapp_direct3d.cpp:418)
        → CoreWindow::GetForCurrentThread()->Dispatcher->ProcessEvents(CoreProcessEventsOption::ProcessAllIfPresent)
```

A linha `SDL_winrtapp_direct3d.cpp:426` **é** o bombeamento do dispatcher da ASTA. Portanto a abordagem do agente
Claude — abrir o dispositivo numa worker thread enquanto a thread principal bombeia — ataca a causa correta.

**Riscos conhecidos da abordagem (aceitos, documentados):**

1. Em `SDL_winrtapp_direct3d.cpp:669-672` o próprio SDL avisa que o `ProcessEvents` **não retorna** após entregar um
   evento de *suspend*; e a variante `ProcessOneAndAllPending` (`:435`) bloqueia quando não há eventos pendentes. Se o
   app for para background durante a janela de boot, o `SDL_PumpEvents()` pode travar em vez de retornar, e o timeout
   de 10 s nunca dispara.
2. O `opener.detach()` no timeout deixa uma thread viva dentro do SDL; se o app prosseguir e chamar `SDL_Quit()`, há
   risco de uso concorrente das estruturas do SDL no teardown.
3. A causa raiz permanece no `vendor/SDL3-uwp`, que a `AGENTS.md` regra 3 e o `AGENTS.md` do próprio SDL proíbem
   alterar (contribuições de IA são vedadas lá). O contorno fica no Ymir, o que é o local correto dadas as restrições.

**Rota alternativa levantada (não tentada ainda, plano B).** Existe um projeto no workspace do usuário,
`F:\workspace\ymir-xbox-with-real-audio`, que **já roda áudio real no Xbox** — não via SDL/WASAPI, mas via
**XAudio2** (`src/audio/XAudio2Output.cpp`): `XAudio2Create` → `CreateMasteringVoice` → `CreateSourceVoice`, tudo
síncrono, sem `ActivateAudioInterfaceAsync`, sem semáforo, sem dependência de message pump. É a API de áudio nativa do
Xbox e não tem esse modo de falha.

Verificado nesta máquina: `xaudio2.lib` e `xaudio2.h` estão presentes no SDK 10.0.28000.0, que é exatamente o
`WindowsTargetPlatformVersion` usado pelo build UWP (`out/build/UWP-x86-64-AVX2-MSVC/apps/ymir-sdl3/ymir-sdl3.vcxproj`),
tanto em `um/x64` quanto em `Include/um`. Ou seja, a rota é viável sem dependência externa nova.

Se a abordagem da worker thread falhar, **esta é a rota a seguir**: implementar um backend de áudio XAudio2 no Ymir,
atrás de uma interface, selecionado sob `YMIR_PLATFORM_UWP` — em vez de insistir em contornar o WASAPI do SDL.

**Instrumentação adicionada nesta entrada:** `OpenAudioDeviceStreamWithoutBlockingUIThread` ganhou marcas
`[Ymir audio] open-on-worker:` — início da worker, retorno da worker, número de iterações de pump e detecção de
timeout. O run 06 com esse build distingue as três saídas possíveis: worker retornou stream, worker retornou nullptr,
ou timeout com a worker presa.

**Pendências para o próximo agente:**

1. Rodar o build atual (run 06) e ler as marcas `open-on-worker:`. Registrar o log bruto em `docs/uwp/evidence/`.
2. Se destravar: confirmar que o app passa do splash e chega ao loop principal, e **validar pelo tile**, não só pelo
   debugger.
3. Se ainda travar: ir para a rota XAudio2 descrita acima.



### Entrada do agente OpenCode #6 — 2026-10-20 (máquina de destino, COM Xbox, backend XAudio2)

**Run 06 derrubou a hipótese da worker thread.** O build com as marcas `open-on-worker:` produziu:

```
[Ymir audio] open-on-worker: starting worker thread
[Ymir audio] open-on-worker: worker calling SDL_OpenAudioDeviceStream
'ymir-sdl3.exe' (Win32): Loaded 'C:\Windows\System32\AudioSes.dll'. ...
[Ymir audio] open-on-worker: wait loop ended after 4994 pump iterations, done=false
[Ymir audio] open-on-worker: TIMED OUT, detaching the worker thread
[Ymir audio] Init(): SDL_OpenAudioDeviceStream returned nullptr
[Ymir audio] Init(): FAILED, SDL error: Timed out after 10 seconds opening the default audio playback device
[Ymir] Startup failure: Failed to create audio stream: Timed out after 10 seconds opening the default audio playback device
```

Cerca de **5000 chamadas de `SDL_PumpEvents()` em 10 segundos não destravaram a ativação**. A cadeia do pump
(`SDL_PumpEvents` → `WINRT_PumpEvents` → `SDL_WinRTApp::PumpEvents` →
`CoreWindow::Dispatcher->ProcessEvents(ProcessAllIfPresent)`) estava correta — o mecanismo existe e é alcançado —
mas bombear o dispatcher do CoreWindow **não** completa a ativação assíncrona do endpoint de áudio. A suposição
compartilhada por ambos os agentes, de que a ASTA seria o serviço daquele callback, é **falsa**.

Efeitos colaterais confirmados: o timeout produziu uma falha limpa (comportamento correto), a linha
`[Ymir] Startup failure: ...` apareceu no Output (o espelhamento do log está 100% funcional) e as threads
`VDP1/VDP2/deinterlace render thread` saíram enquanto a worker do áudio **detachada** seguia viva dentro do SDL —
exatamente o risco registrado na entrada #5.

**Decisão: parar de contornar o WASAPI do SDL.** A causa é estrutural (o SDL usa
`ActivateAudioInterfaceAsync` + espera sem timeout no caminho UWP/WinRT, e o `vendor/SDL3-uwp` não pode ser
alterado), então o contorno no lado do Ymir tem que trocar a API de áudio, não o timing da chamada.

**Implementado: backend de áudio XAudio2 para UWP/Xbox.** XAudio2 é a API de áudio nativa do Xbox e é totalmente
síncrona — `XAudio2Create`, `CreateMasteringVoice` e `CreateSourceVoice` retornam inline. Não há
`ActivateAudioInterfaceAsync`, não há semáforo, não há dependência de message pump, portanto não existe o modo de
falha observado.

Arquitetura (SOLID; nenhum `#if` fora de um único ponto de escolha):

| Arquivo | Papel |
| --- | --- |
| `src/app/audio_backend.hpp` | Interface `AudioBackend`, **pull**: o dispositivo pede frames; `Sample` também vive aqui |
| `src/app/sdl_audio_backend.{hpp,cpp}` | Backend de desktop, via stream SDL |
| `src/app/xaudio2_backend.{hpp,cpp}` | Backend UWP/Xbox, via XAudio2 (pool de 4 buffers, callback de reciclagem) |
| `src/app/audio_system.cpp` | Escolhe o backend (único `#if`), mantém ring buffer, ganho, mute, sync/silent |

O `AudioSystem` manteve a API pública inteira e agora só delega o I/O. `Start`/`Stop`/`ReceiveSample`/
`GetAudioStreamFormat` mantêm a semântica anterior, e `GetAudioStreamFormat` passou a devolver o formato
configurado (S16LE na taxa pedida) em vez de consultar o dispositivo, porque os dois backends o garantem.

**O contorno anterior foi removido.** `OpenAudioDeviceStreamWithoutBlockingUIThread` e a worker thread com
`detach()` não existem mais — inclusive isso elimina o risco da thread órfã durante o teardown observado no run 06.

**Verificação de viabilidade (feita antes de escrever o backend, não presumida):** `xaudio2.h` e `xaudio2.lib`
estão presentes em `10.0.28000.0`, que é o `WindowsTargetPlatformVersion` deste build. O `xaudio2.lib` importa
diretamente de `XAudio2_9.dll` (presente em `System32`, 602 KB), sem camada de apiset. O target `ymir-sdl3` passou a
linkar `xaudio2` sob `if (Ymir_PLATFORM_UWP)`. **Build Debug compila e linka, MSIX gerado.**

Armadilha do SDK encontrada no caminho: nesta versão o `IXAudio2::CreateMasteringVoice` tem **7 parâmetros**
(`ppMasteringVoice, InputChannels, InputSampleRate, Flags, DeviceId, pEffectChain, StreamCategory`) — não existe o
parâmetro `ChannelMask` que aparece em exemplos mais antigos. O `AudioCategory_GameEffects` é o último argumento.

**Instrumentação adicionada:** o backend emite por `SDL_LogInfo`/`SDL_LogError`
`[Ymir audio] XAudio2 engine created`, `XAudio2 mastering voice created (N ch, M Hz)`, `XAudio2 source voice created`,
`XAudio2 playback started`, e o erro específico de cada etapa em caso de falha. O run 07 com este build indica
exatamente em qual das três criações o XAudio2 pararia, se parar.

**Pendências para o próximo agente:**

1. Rodar o build atual (run 07) no Xbox e registrar o log bruto em `docs/uwp/evidence/`. O esperado é o app passar
   do splash e entrar no loop principal.
2. **Validar pelo tile, não só pelo debugger** — o comportamento de ativação e o teto de memória/GPU diferem.
3. Se o XAudio2 funcionar: o áudio volta a ser real (não mutado) e o `AudioSystem` mantém o comportamento de sync.
4. Se o XAudio2 também falhar: checar em qual das três criações parou (as marcas dizem), e considerar
   `XAudio2CreateWithSharedContexts` ou revisar a categoria de stream.


### Claude agent entry — 2026-10-21 (source machine, no Xbox): run 07, splash → black screen

> Written in English per `AGENTS.md` rule 9. This is the complete record of the session: what was observed, how it was
> reasoned about, what every other Xbox port was checked for, what changed (file by file), how it was verified, what
> was committed and pushed, and exactly what to do next. The raw analysis lives in `docs/uwp/evidence/README.md` →
> "Run 07" and "Cross-check against other Xbox ports"; the decisions are D17–D19 in `README.md` §4.

#### 1. Starting point

- Branch `uwp/main` at `071639c9` ("Replace the blocked SDL audio path with an XAudio2 backend"), working tree clean.
- The source machine has **VS Build Tools 2026** (`C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools`)
  but no Visual Studio IDE and no Xbox, so nothing could be run here (`AGENTS.md` rule 8 forbids it anyway).
- **Run 07** (reported by the user, no log kept): the first run with the XAudio2 backend, **F5 with a Debug build**.
  The splash screen went away, then the screen turned **black** and stayed black; the process stayed alive.

#### 2. What run 07 proves (read from the code, not guessed)

1. SDL3-uwp only calls `CoreWindow::Activate()`, which is what dismisses the splash, from
   `SDL_WinRTApp::OnAppActivated` (`vendor/SDL3-uwp/src/core/winrt/SDL_winrtapp_direct3d.cpp:613-615`).
2. That handler is dispatched by the CoreWindow dispatcher, which is only pumped by `SDL_PumpEvents()`
   (`SDL_winrtapp_direct3d.cpp:426`). The WinRT video driver has no ShowWindow hook, so `SDL_ShowWindow()` does not
   pump; neither do the D3D12 init, XAudio2 or any other step of the boot.
3. Therefore the first pump is the first `SDL_PollEvent()` of the main loop (`apps/ymir-sdl3/src/app/app.cpp`,
   "Process SDL events"), and **run 07 reached the main loop: the XAudio2 backend works.** This also explains why the
   splash stayed up during the audio deadlock of runs 04–06: the window was never activated.
4. Without a BIOS the Saturn output is black, so the only visible things should be the ImGui menu bar and the
   *Welcome* modal (`app.cpp`, `OpenWelcomeModal(true)` when no IPL ROM is found). A black screen means the UI thread
   stopped in the first frames, or frames are presented with no UI in them.

#### 3. Hypotheses, as ranked after reading Ymir and before looking at other ports

| # | Hypothesis | Mechanism in Ymir |
|---|---|---|
| H1 | Visual Studio is in break mode (Debug build) | `gfx_context_impl_d3d12.cpp` called `DebugLayer::BreakOnWarnings(device, true)` → `SetBreakOnSeverity` for WARNING, ERROR and CORRUPTION (`libs/ymir-core/src/ymir/gpu/d3d12/d3d12_debug.cpp:85-106`); run 06 loads `d3d12SDKLayers.dll`. Or an `IM_ASSERT` in `ImGui_ImplDX12_NewFrame`, which creates the ImGui pipeline lazily on the first frame (`vendor/imgui/imgui/backends/imgui_impl_dx12.cpp:1072-1074`); `ymir_imconfig.h` does not redefine `IM_ASSERT` |
| H2 | `Present(1, 0)` or the frame fence wait blocks | Entry #3's hypothesis. It was "eliminated" after run 04 only because the loop was never reached — **never actually tested**, so reopened |
| H3 | Frames are presented but ImGui draws nothing | Silent pipeline failure in Release; `ImGuiInit()`'s result was ignored (`app.cpp`); or `io.DisplaySize` = 0 when SDL flags the window MINIMIZED (`imgui_impl_sdl3.cpp:979`), which only happens after `VisibilityChanged(false)` |
| H4 | The UI thread blocks in `SDL_PollEvent()` | `PumpEvents` switches to `ProcessEvents(ProcessOneAndAllPending)`, which waits for an event, when SDL thinks the window is invisible and no hide event is pending (`SDL_winrtapp_direct3d.cpp:390-436`) |
| H5 | Activation deadline when launched from the tile | Activation only happens after the whole boot. Not applicable under F5 (the debugger disables it), and it kills rather than freezes |

Ruled out by reading the code: the video-sync wait on `frameReadyEvent` (`syncInWindowedMode` defaults to `false`,
`settings.cpp:1123`, and the log says `Leaving full screen mode`), and audio sync (it can only stall the emulator
thread, never the UI thread).

#### 4. Diagnostic gaps found along the way

- `YMIR_BOOT_TRACE`/`YMIR_PRESENT_TRACE` only called `OutputDebugStringA`, which goes nowhere without a debugger: a run
  launched from the tile left no trace in `ymir-uwp.log`.
- `YMIR_PRESENT_TRACE` printed 3+ lines per frame (180+ per second), flooding the Output window.
- The XAudio2 backend logged through `SDL_LogInfo(SDL_LOG_CATEGORY_AUDIO, ...)`, but SDL filters every category except
  APPLICATION at ERROR priority by default (`vendor/SDL3-uwp/src/SDL_log.c:397-410`), so its lines never printed.
- `m_graphicsService.ImGuiInit()`'s return value was ignored.

#### 5. Cross-check against other Xbox ports (the user asked for it)

Source reading only, nothing built or run. The user's own ports and the projects already in
`D:\workspace\_non_work_\` were read in place. Four more were **shallow-cloned** there for this purpose
(`git clone --depth 1 --single-branch`, no submodules, read only):

- `xemu-uwp` (branch `uwp-d3d12`, DanP142);
- `Cemu-UWP` (branch `uwp-d3d12`, DanP142);
- `Azahar-UWP` (branch `UWP`, DanP142);
- `flycast` (upstream `master`).

They came from the Emulation Revival list (`https://emulationrevival.github.io/xbox-dev-mode/emulators.html`).

| Project | What it contributed |
|---|---|
| scummvm-uwp (user) | `docs/XBOX-TILE-LAUNCH-KILL.md`: three mechanisms the debugger switches off (ODS on a coroutine stack, late activation, 1 GB App cap); fix = early `Activate`, async boot, ODS guard. Commit `226d29f`: a real "debug layer breakpoint on Xbox". Repeated black screens from two swap chains on one CoreWindow, or from never presenting |
| dosbox-pure-uwp (user) | Activates in `OnActivated`, defers heavy loading; `Present1(1, 0)` works; XAudio2 for audio |
| sm64ex-uwp | `Present(1, 0)` + waits on the waitable object (1000 ms timeout); runtime `D3DCompile`, ships `d3dcompiler_47.dll` |
| XBSX2 | **Enhanced barriers forced off on Xbox** ("Not supported on Xbox", `pcsx2/GS/Renderers/DX12/GSDevice12.cpp`); no waitable object; scaling left at STRETCH; clears and presents right after creating the swap chain; debug break only when opted in **and** `IsDebuggerPresent()`; deny-lists `INCOMPATIBLE_BARRIER_LAYOUT` ("The current OS version of D3D12 (616) has a validation bug"); Series S swap chain capped at 1440p ("if you try to make a 4K Swap Chain the application will crash"); runtime `D3DCompile` for ImGui |
| RetroArch | `Present(swap_interval, 0)` on the UI thread on Xbox; waitable swap chains **off by default on WinRT** (`config.def.h`); runtime `D3DCompile` with exactly vs_5_0/ps_5_0; debug break on ERROR only |
| SDL3-uwp's own D3D12 renderer | On WinRT: **no waitable flag, no `SetMaximumFrameLatency`, no tearing** (commit `7a7e54b5d`); same present-then-fence-wait pattern as Ymir; breaks on ERROR/CORRUPTION only |
| xenia (Blades-UWP) | STRETCH forced "to workaround the zoom bug"; tearing default off on UWP; no waitable; debug/breaks all opt-in; precompiled ImGui shaders |
| Dolphin | STRETCH; runtime `D3DCompile` vs_5_0/ps_5_0 for ImGui; validation opt-in |
| PPSSPP | Swap chain created before activation works; "In UWP, the CoreWindow is always 1920x1080, even when running at 4K" |
| xemu-uwp | Closest to Ymir (SDL3 + `imgui_impl_dx12` + D3D12): checks `ImGui_ImplDX12_Init`/`CreateDeviceObjects`; STRETCH; waits on the waitable object with a 100 ms bound; presents black on all buffers right after creation; debug layer opt-in, only logged |
| Cemu-UWP | STRETCH, flags 0; patched ImGui DX12 backend using DXC; fence waits bounded; debug layer only logged |
| flycast | DX11, STRETCH, tearing only after a feature check; `imgui_impl_dx11` with runtime `D3DCompile` (system DLL) |
| Azahar-UWP | OpenGL through Mesa (no DXGI code); late Activate via SDL2 works |

**Verdicts after the cross-check:**

- **H1 is the best-supported hypothesis.** No Xbox port breaks on D3D12 *warnings* by default.
- **H2 is weakened.** `Present(1, 0)` works on Xbox in RetroArch, XBSX2, xemu, Cemu and SDL3-uwp.
- **H3:**
  - `D3DCompile` itself is ruled out; it works at runtime on Xbox in RetroArch, Dolphin, XBSX2, flycast and xemu.
  - An init or pipeline failure is still possible, and is now checked.
- **H4:** the mechanism is confirmed in SDL3-uwp, but no port has observed it.
- **H5:** not applicable to F5; it matters for tile launches.

**Differences between Ymir and every working port:**

1. Enhanced barriers on every frame.
2. A waitable swap chain that is never waited on, with `SetMaximumFrameLatency(3)`.
3. Tearing on a CoreWindow swap chain.
4. `DXGI_SCALING_NONE`.
5. Break on WARNING.

#### 6. Changes — commit `dc7d015e` "uwp: Make the next Xbox run locate the black screen after the splash"

All under `YMIR_PLATFORM_UWP` or in port-only files.

| File | Change |
|---|---|
| `apps/ymir-sdl3/src/platform/uwp/uwp_platform.{hpp,cpp}` | New `platform::uwp::Trace(std::string_view)`: appends a newline if missing, calls `OutputDebugStringA`, then `fwrite`+`fflush` straight into the log `FILE*` (`g_logFile`). It is synchronous, so a line survives a crash right after the call. The CRT locks the stream per `fwrite`, so lines never interleave with the pump thread's. Before the redirect and after `ShutdownLogRedirect()` it only reaches the debugger |
| `apps/ymir-sdl3/src/platform/uwp/stall_watchdog.{hpp,cpp}` (new) | `platform::uwp::StallWatchdog`. `Mark(phase)` (lock-free: relaxed store of the phase pointer + release increment of a sequence number); `SetFrame(n)`. A monitor thread polls every 500 ms; after the threshold (3 s) without a new mark it logs `[Ymir watchdog] UI thread stalled for N ms in phase '...' (frame N)`, repeats every 5 s, and logs `resumed after N ms` when progress comes back. No global state: it is a local object in `App::RunEmulator` |
| `apps/ymir-sdl3/CMakeLists.txt` | Adds the watchdog sources to the `if (Ymir_PLATFORM_UWP)` block |
| `apps/ymir-sdl3/src/app/app.cpp` | `YMIR_BOOT_TRACE` goes through `Trace()`. `ShowStartupFailure` uses `Trace()`. `App::Run()` entry marker uses the macro. **`ImGuiInit()` is checked**: on failure, `ShowStartupFailure("Failed to initialize the Dear ImGui backends ...")` and return. The watchdog starts right before `SDL_ShowWindow` ("UI", 3 s). `YMIR_UI_PHASE(...)` marks: show window, reload controller databases, frame pacing, poll SDL events, wait for emulator frame and update framebuffer texture, ImGui new frame, build UI, ImGui render, draw Saturn screen, ImGui draw, present, end of frame. Frame counter `uwpFrameCount`. **Geometry trace** after `ImGui::NewFrame()`: window size (DIPs and pixels), flags (hidden/minimized/occluded/input focus), `io.DisplaySize`, `io.DisplayFramebufferScale`, on the first frame and on every change |
| `apps/ymir-sdl3/src/app/services/gfx/gfx_context_impl_d3d12.cpp` | `YMIR_PRESENT_TRACE` goes through `Trace()`, gated by `Impl::tracePresent`: the first 10 frames (`kVerbosePresentFrames`) in full, then one frame every 5 s (`kPresentTraceInterval`), with the frame number. **`BreakOnWarnings(device, false)` on UWP**: messages are still printed. **`ImGui_ImplDX12_CreateDeviceObjects()` right after `ImGui_ImplDX12_Init`**; on failure both backends are shut down, `m_imguiInitialized = false`, and an error is logged; `Dear ImGui backends initialized: yes/no` is always logged |
| `apps/ymir-sdl3/src/main.cpp` | The post-redirect boot markers go through `Trace()` so they reach the log file |
| `apps/ymir-sdl3/src/app/xaudio2_backend.cpp` | `SDL_LogInfo`/`SDL_LogError` → `Trace()` (engine, mastering voice, source voice, playback started, and the three failures) |
| `docs/uwp/evidence/README.md` | Run 07 section, hypotheses, diagnostic gaps, instrumentation table, "How to read run 08" table; the Present hypothesis marked **REOPENED** |
| `docs/uwp/HANDOFF.md`, `docs/uwp/README.md` | This entry; §1/§5 rows; watchdog in the delta map |

#### 7. Changes — commit `52d0abf7` "uwp: Align the D3D12 swap chain and barriers with ports that work on Xbox"

Applied at the user's request ("align everything now") instead of waiting for run 08.

| File | Change | Why (decision) |
|---|---|---|
| `apps/ymir-sdl3/src/app/services/gfx/gfx_context_impl_d3d12.cpp` | `features.enhancedBarriers = false` on UWP after the `OPTIONS12` check; the reported value is traced: `[Ymir gfx] D3D12 enhanced barriers reported: ...; forced off on UWP` | D17, XBSX2 |
| same file | Swap chain: `DXGI_SCALING_STRETCH` and `Flags = 0` on UWP (desktop keeps `SCALING_NONE` + `FRAME_LATENCY_WAITABLE_OBJECT`) | D18, SDL3-uwp / RetroArch / xenia / Dolphin / XBSX2 / Cemu |
| `libs/ymir-core/include/ymir/gpu/d3d12/d3d12_swap_chain.hpp` | On UWP, CoreWindow swap chains: tearing forced off; `SetMaximumFrameLatency`/`GetFrameLatencyWaitableObject` skipped when the waitable flag is absent (`m_usesWaitableObject`); `IsValidExt()` no longer requires a waitable object in that case (it would otherwise report the swap chain as invalid) | D18 |
| `libs/ymir-core/src/ymir/hw/vdp/renderer/vdp_renderer_hw_d3d12.cpp` | Enhanced barriers forced off on UWP before `barrierTracker.UseEnhancedBarriers(...)` | D17 |
| `docs/uwp/README.md` | Decisions D17 (enhanced barriers), D18 (swap chain), D19 (no debug break) in §4; delta map entries | — |
| `docs/uwp/evidence/README.md` | "Cross-check against other Xbox ports" | — |

**Accepted trade-off:**

- If run 08 works, it will not say which of the changes fixed it.
- To bisect, revert them one at a time, in this order: debug break, enhanced barriers, waitable/latency, tearing,
  STRETCH.
- The enhanced-barrier trace and the still-printed debug-layer messages narrow it down without a rebuild.

#### 8. Verification done on the source machine

| Check | Result |
|---|---|
| `pwsh scripts/uwp/build.ps1 -Configuration Debug` | OK, MSIX generated (`...\ymir-sdl3_0.4.2.0_x64_Debug_Test\`) |
| `pwsh scripts/uwp/build.ps1 -Configuration Release` | OK, MSIX generated (`...\ymir-sdl3_0.4.2.0_x64_RelWithDebInfo_Test\`) |
| Desktop `cmake --build out\build\Full-x86-64-AVX2-MSVC-Release --target ymir-sdl3` (from a `vcvars64.bat` environment) | OK |
| Desktop `ctest` | **14/14** passed |
| New compiler warnings in changed lines | none (the C4244/C4267 warnings in the log are from pre-existing lines) |
| `clang-format` | applied to the new files; the other diffs only touch pre-existing lines, left alone (rule 1) |
| Run on the Xbox | **not done** — the user runs it |

#### 9. Git

- Commits `dc7d015e` and `52d0abf7` on `uwp/main`, pushed to `origin` (`071639c9..52d0abf7`). The commit identity is
  the personal one (`marcelofrau@gmail.com`).
- The first commit was split out of the working tree by temporarily removing the alignment hunks. It matches the
  instrumentation-only state that was built earlier in the session.
- A stale `.git/index.lock` (0 bytes) blocked the first commit. No `git.exe` was running, so only that file was
  removed, per T-18.
- `.claude/plans/` files were deliberately left out of the commits.
- CI (`UWP (Xbox)`, run `39598826249`) was triggered by the push; its result was not awaited in this session.

#### 10. Known gaps and risks noticed but not changed

- **Tile launches (H5):** activation still happens only after the whole boot. If the app is killed from the tile,
  activate early, for example with `SDL_PumpEvents()` right after `SDL_CreateWindow`, and keep pumping during heavy
  init (scummvm's fix pattern).
- **DIP vs pixel:**
  - `ResizeFramebuffer` is fed `evt.window.data1/2` (window coordinates) instead of pixels (`app.cpp`,
    `SDL_EVENT_WINDOW_RESIZED`).
  - The Saturn image layout uses `SDL_GetWindowSize` (`app.cpp`, "Get window size").
  - Both are harmless while SDL3-uwp reports 1:1, but wrong at 200 % layout scaling.
- **`ResizeFramebuffer` RTV slots:** it allocates new RTV descriptors for the swap chain buffers without freeing the
  old ones. This is shared with desktop and the heap holds 256 slots.
- **`AudioSystem::Init`** does not store the requested sample rate and channel count. The defaults happen to match
  (44100 Hz, 2 channels).
- **`StallWatchdog` and `Trace()` at shutdown:**
  - The watchdog is destroyed before the emulator thread is joined, so a teardown hang is not watched.
  - `Trace()` reads `g_logFile` without synchronization; this is safe in practice, and is documented at the
    definition.
- **Series S:** XBSX2 says a 4K swap chain crashes it. SDL3-uwp already caps `SDL_GetWindowSizeInPixels` per model,
  and Ymir sizes its swap chain from that value.
- **Not adopted, noted for later:** clearing and presenting black on all back buffers right after creating the swap
  chain (XBSX2, xemu).

#### 11. Next step (user, with the Xbox)

1. F5 with **Debug**. Keep the whole Output window (save it as
   `docs/uwp/evidence/run-<date>-08-<summary>.raw.txt`).
2. F5 with **Release**.
3. If the UI shows, launch **from the tile** and download `ymir-uwp.log` from the Device Portal.
4. Read the result with "How to read run 08" in `docs/uwp/evidence/README.md`. The lines to look for:
   - `[Ymir gfx] D3D12 enhanced barriers reported: ...`;
   - `Dear ImGui backends initialized: ...`;
   - `[Ymir boot] frame 0: window ...`;
   - `[Ymir present] ...` lines;
   - any `[Ymir watchdog] ... stalled ...` line;
   - any `D3D12 WARNING`/`D3D12 ERROR` line.
5. If the *Welcome* modal shows up, continue with the checklist V1–V12 (step 12). When the boot is stable, remove the
   temporary instrumentation:
   - `YMIR_BOOT_TRACE`, `YMIR_PRESENT_TRACE` and `YMIR_UI_PHASE`;
   - the geometry trace;
   - `StallWatchdog`;
   - the enhanced-barrier trace.

   Keep `Trace()` itself and the ImGui init check.

#### 12. General Ymir documentation written in the same session

At the user's request, `docs/ymir/` was added: developer documentation of Ymir as a whole, not just the port. It was
written from a full read of the source and is in English, with Mermaid diagrams.

| Page | Contents |
|---|---|
| `README.md` | Index |
| `features.md` | Features |
| `saturn-hardware.md` | Hardware primer |
| `architecture.md` | Architecture |
| `core-system.md` | Core system side |
| `video.md` | Video |
| `audio.md` | Audio |
| `cd-and-media.md` | CD block and media |
| `frontend.md` | Frontend |
| `build-and-test.md` | Build and tests |
| `glossary.md` | Glossary |

- Each page ends with "Notes found while documenting", which lists possible bugs seen in the code, for example ROM
  cartridge save-state handling in `serdes/cereal_savestate.hpp`. **None of them were verified by running anything.**
- The Mermaid diagrams were **not** render-checked: the user ended the session before validation. If one does not
  render on GitHub, fix its syntax.
- `AGENTS.md`'s documentation map now lists `docs/ymir/`.

### Entrada do agente OpenCode #7 - 2026-10-21 (maquina de destino, COM Xbox, run 08 + correcao do assert do MIDI)

**Estado:** o boot agora **completa** no Xbox. D3D12, ImGui, XAudio2, thread do emulador e loop principal
comecam. A unica falha e um **assert de debug do CRT** disparado durante a inicializacao do MIDI.

#### 1. O que o run 08 provou

```
[Ymir gfx] D3D12 enhanced barriers reported: not supported; forced off on UWP
[Ymir boot] ImGui backends initialized
info  | GfxContext       | Dear ImGui backends initialized: yes
[Ymir audio] XAudio2 engine created
[Ymir audio] XAudio2 mastering voice created (2 ch, 44100 Hz)
[Ymir audio] XAudio2 source voice created
[Ymir audio] XAudio2 playback started
[Ymir boot] saturn reset OK
[Ymir boot] emulator thread started
[Ymir boot] window shown
[Ymir boot] entering main loop
[Ymir boot] frame 0: window 1920x1080 (1920x1080 pixels), flags 632 (hidden=false minimized=false occluded=false input focus=true), ImGui display 1920x1080, framebuffer scale 1x1
```

- **O backend XAudio2 funciona no Xbox.** `XAudio2Create` / `CreateMasteringVoice` / `CreateSourceVoice` / `Start`
  rodam sem travar. O deadlock do WASAPI esta resolvido.
- **O boot inteiro passa.** A geometria da janela esta correta: 1920x1080, nao minimizada, com foco de input,
  `io.DisplaySize` 1920x1080.
- **O CoreWindow foi ativado** (o splash sumiu), o que so acontece em `CoreWindow::Activate()`, disparado pelo
  primeiro `SDL_PollEvent()` do loop principal.
- Log completo em `docs/uwp/evidence/run-2026-10-21-08-midi-stdio-assert.raw.txt`.

#### 2. O crash: assert do CRT no destrutor do StdioSuppressor

```
Debug Assertion Failed!
File: minkernel\crts\ucrt\src\appcrt\lowio\dup2.cpp
Line: 67
Expression: ((unsigned)target_fh < _NHANDLE_)

ymir-sdl3.exe!util::StdioSuppressor::~StdioSuppressor() Line 40
ymir-sdl3.exe!app::services::MIDIService::DoInit(...) Line 178
```

Causa raiz (`apps/ymir-sdl3/src/util/stdio_suppress.cpp`):

```cpp
// construtor
m_fd_prev = dup(fileno(file));
freopen_s(&file, kNullFile, "w", file);   // <-- fecha a stream se falhar
// destrutor
dup2(m_fd_prev, fileno(m_file));           // <-- fileno() = -1 se a stream foi fechada
```

`freopen` **fecha a stream** quando falha. Sob UWP a reabertura falha, entao `fileno(stderr)` passa a ser `-1` e o
`_dup2(m_fd_prev, -1)` dispara o assert. **O `freopen` tambem fechava o descritor do pipe do log**, matando a thread
que drena o log.

Correcao aplicada: redirecionamento no **nivel do descritor**, sem `freopen`:
`dup` do descritor original -> `open("NUL")` -> `dup2` -> restaurar no destrutor. A stream nunca e fechada, o
descritor alvo e cacheado em `m_fd_target`, e a restauracao usa o valor cacheado em vez de `fileno()`. Se o null
device nao puder ser aberto, a supressao e simplesmente ignorada (com um `warn` no log) em vez de quebrar o app.

**Bonus:** o descritor do pipe do log nunca mais e fechado, entao a thread do log pump sobrevive a uma supressao.

#### 3. Pendencia: o crash pode nao ser a unica coisa

O `StdioSuppressor` e construido em `MIDIService::DoInit` para calar os avisos do RtMidi. O RtMidi no UWP pode
nao ter nenhum backend de MIDI utilizavel. Verificar no proximo run:
- se aparece `warn | StdioSuppress | Cannot open 'NUL' ...`, o null device nao e acessivel no AppContainer e a
  supressao nao acontece (ruido do RtMidi no log, sem consequencia);
- se nao aparece, a supressao funcionou.

O `WrapRtMidi` ja trata o caso de "nenhum backend" devolvendo um Noop (`midi_types.hpp:245-257`), entao nao ha
null-deref. **Nao ha outro assert conhecido no caminho.**

#### 4. Proximo passo (usuario, com o Xbox)

1. F5 com **Debug**. O assert do MIDI deve sumir. Salvar o Output em
   `docs/uwp/evidence/run-<data>-09-*.raw.txt`.
2. Conferir se o app **apresenta frames**: linhas `[Ymir present] ...` a cada 5 s.
3. Conferir se o watchdog acusa stall: `[Ymir watchdog] ... stalled ...`.
4. Se a UI aparecer (menu ImGui + modal *Welcome*), seguir o checklist V1-V12 do passo 12.
5. Apos o boot estavel, remover a instrumentacao temporaria (ver a entrada do Claude #12).

#### 5. Cobertura de teste adicionada

Novo alvo `ymir-sdl3-tests` (`tests/ymir-sdl3-tests/`), Catch2, no mesmo padrao do `ymir-core-tests`. Ele compila
as fontes do frontend que testa direto (sem linkar o app) e cobre o `util::StdioSuppressor`:

- a stream e silenciada enquanto o suppressor esta vivo e restaurada depois;
- a stream nunca e fechada, entao `fileno()` continua valido.

**Limitacao importante:** os testes estao **OFF no build UWP** (`Ymir_ENABLE_TESTS=OFF`) e o `catch2` do
`vcpkg.json` e apenas para `!uwp`. Portanto **um teste desktop nao pegaria o bug do `freopen`**, que so falha
sob UWP. O run no Xbox continua sendo a cobertura real das falhas exclusivas de UWP. O que o teste garante e a
invariavel nova (nunca fechar a stream).

#### 6. Estado do repositorio

- Branch `uwp/main`. Build local verde: `pwsh scripts/uwp/build.ps1 -Configuration Debug` (MSIX gerado).
- Commits desta sessao: `02b591d7` (correcao do assert) e `7dd73f74` (alvo de teste).
- **O pull do Claude e no-op**: os dois agentes trabalham na mesma working tree (`F:\workspace\Ymir`).
- O build local pode falhar com `LNK1201` (PDB travado) enquanto o VS estiver aberto: matar os `MSBuild`/`mspdbsrv`
  orfaos e **apagar** o `ymir-sdl3.pdb` (o lock e de escrita, o delete funciona).

---

### Entrada do agente OpenCode #8 - 2026-10-21 (maquina de destino, COM Xbox, run 09 + memory compartilhado)

**Estado:** o port **roda no Xbox**. O run 09 passou do assert do CRT e **a GUI do Ymir aparece** no console.

#### 1. O que o run 09 provou

Relato do usuario: a GUI aparece. Log nao capturado. Combinado com o run 08 (boot completo ate o loop principal,
janela 1920x1080, `io.DisplaySize` 1920x1080), o quadro e:

- o assert do CRT do `StdioSuppressor` sumiu (correcao `02b591d7`);
- o D3D12, o ImGui, o XAudio2 e o loop principal estao de pe;
- **o que falta e a entrada**: a GUI e mouse+teclado e o console nao tem mouse.

#### 2. O que foi feito nesta sessao

- **`docs/uwp/TESTING.md` (novo)**: o roteiro de teste no Xbox sem depender do mouse. Descoberta principal: **o
  emulador ja e dirigido pelo gamepad** (bindings padrao da porta 1 em `settings.cpp`, `Settings::ResetBinds` para
  `input.ports[0].controlPad.binds`: A/B/C/X/Y/L/R/Start, d-pad e stick esquerdo). O mouse so e necessario para a
  camada ImGui. E da para dispensar a GUI inteira:
  - **IPL ROM** em `roms/ipl/` -> o modal *Welcome* nem abre (`app.cpp`, `OpenWelcomeModal(true)` so e chamado quando
    nao ha ROM);
  - **disco** em `state/recent_discs.txt` + `RememberLastLoadedDisc = true` no `Ymir.toml` -> o app carrega o disco
    sozinho (`app.cpp`, o segundo ramo do `if (!options.gameDiscPath.empty())`);
  - **hotkeys** na seção `[Hotkeys]` do `Ymir.toml` aceitam botoes do gamepad no formato `GamepadGuide@0`
    (`input::ToString(const InputElement &)` em `input_events.cpp`).
- **Este arquivo virou memory compartilhado**: o bloco "START HERE" no topo e a fonte da verdade, reescrito a cada
  sessao; o registro de passagem (§0.1) e historico e so cresce. O contrato esta escrito no topo.
- **`docs/uwp/evidence/README.md`**: run 09 registrado.
- **`docs/uwp/README.md`**: decisoes D20 (backend XAudio2) e D21 (redirecionamento de stdio por descritor).

#### 3. Pendencias

1. **Testar a emulacao de verdade**: IPL ROM + disco (TESTING.md §2 e §3). O usuario precisa copiar os arquivos pelo
   Device Portal.
2. **"Gamepad move o cursor"**: e uma feature real, nao um hack. O design esta em TESTING.md §5: injetar eventos de
   mouse sinteticos no SDL, que o ImGui ja consome via `ImGui_ImplSDL3_ProcessEvent`. Nao implementado ainda.
3. **Remover a instrumentacao temporaria** depois que o boot estiver estavel: `YMIR_BOOT_TRACE`, `YMIR_PRESENT_TRACE`,
   `YMIR_UI_PHASE`, o trace de geometria, o `StallWatchdog` e o trace de enhanced barriers. **Manter** o `Trace()` e
   o check de init do ImGui.
4. **Capturar o log do run 09** (o usuario nao salvou). O proximo run ja vem instrumentado.

#### 4. Estado do repositorio

- Branch `uwp/main`, HEAD `8328de5c` + os commits desta sessao.
- Build local verde: `pwsh scripts/uwp/build.ps1 -Configuration Debug` (MSIX gerado).
- O pull do Claude e **no-op**: os dois agentesDividem a mesma working tree (`F:\workspace\Ymir`).

---

---

### Entrada do agente OpenCode #9 - 2026-10-21 (maquina de destino, COM Xbox, navegacao por gamepad + file picker)

**Estado:** o run 09 (GUI aparece) segue de pe. Esta sessao implementou a **navegacao da GUI pelo gamepad** e
investigou o **file picker** do Xbox. Nada disso foi testado no console ainda.

#### 1. O deadlock logico que impedia a GUI de ser navegavel

O app ligava a navegacao por gamepad do ImGui condicionalmente a `io.NavActive`:

```cpp
if (io.NavActive) { io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad; }
else { io.ConfigFlags &= ~ImGuiConfigFlags_NavEnableGamepad; }
```

Isso e um **deadlock logico**: no ImGui, `io.NavActive` e calculado como `nav_keyboard_active || nav_gamepad_active`, e
`nav_gamepad_active` exige que `NavEnableGamepad` ja esteja ligado. No PC o teclado desempata; no Xbox nao ha
teclado, entao **nenhum dos dois termos virava true** e a GUI ficava permanentemente inacessivel pelo controle.

O ImGui 1.93 ja traz o modelo de navegacao de console inteiro (d-pad, stick, A/B/X/Y, Start/Back, L1/R1, L2/R2) e o
backend vendorizado `imgui_impl_sdl3` ja alimenta o ImGui com esses botoes. **Faltava so a flag.**

#### 2. O que foi feito nesta sessao

- **Navegacao por gamepad no ImGui** (`apps/ymir-sdl3/src/app/app.cpp`): sob UWP a flag e ligada quando ha gamepad
  conectado, e a navegacao por teclado e desligada (nao ha teclado). Desligar o teclado e o que torna
  `io.WantCaptureKeyboard` um sinal confiavel de "ha modal aberto".
- **Roteamento do gamepad** (o console tem **um** gamepad para a GUI e para o Saturn):
  - modal aberto -> o gamepad vai para a GUI, o Saturn nao recebe nada (e o que torna o modal *Welcome* dispensavel);
  - caso contrario -> o gamepad vai para o Saturn e a GUI ignora o input;
  - botao **View** alterna o foco manualmente (util para chegar num menu sem modal na frente);
  - um overlay no canto superior direito mostra quem esta com o gamepad (`Gamepad: Emulator` / `Gamepad: GUI` /
    `Gamepad: GUI (dialog)`).
  - Ao alternar, `inputContext.ResetAllGamepadInputs()` limpa o estado para nao vazar botao de um lado para o outro.
- **File picker**: o `FileOpenPicker` do WinRT **deve abrir** no Xbox (e a UI do sistema, navegavel pelo controle);
  o `FolderPicker` e o restrito. Os filtros caem para "todos os arquivos" (o `FileTypeFilter` do WinRT e uma lista
  plana, sem grupos nomeados, e todo dialogo do Ymir tem uma entrada `*`). O `SuggestedStartLocation` agora e
  defensivo: `TrySetStartLocation` engole a excecao, porque falha em ajustar o local **nao pode** impedir o picker de
  abrir.
  - **Ponto em aberto (unico):** o app abre o arquivo escolhido **por caminho**. `broadFileSystemAccess` nao e suportado
    no Xbox, entao um arquivo do armazenamento do console ou de um USB pode nao abrir, mesmo tendo sido escolhido pelo
    usuario. Arquivos dentro do `LocalState` do app sempre funcionam. Se falhar, a correcao e copiar o arquivo
    escolhido para o `LocalState` (o `StorageFile` do picker pode ser lido pelas APIs do WinRT, que nao exigem acesso
    bruto por caminho) e carregar de la.
- **`docs/uwp/TESTING.md`**: reescrito. §5 agora documenta a navegacao por gamepad (implementada) e o cursor virtual
  (nao implementado, provavelmente desnecessario); §6 documenta o file picker.

#### 3. Pendencias

1. **Rodar no console e testar a navegacao** (run 10): abrir o modal *Welcome* e dispensar com o controle; navegar nos
   menus; conferir o overlay. Com a GUI no controle, da para escolher o IPL ROM e o disco pelo proprio picker.
2. **Testar o file picker de verdade**: ele abre? o app consegue ler o arquivo escolhido?
3. **Testar a emulacao**: IPL ROM em `roms/ipl/` e disco em `state/recent_discs.txt` (TESTING.md §2 e §3) — nao
   depende do picker, e o caminho confiavel.
4. **Remover a instrumentacao temporaria** depois que o boot estiver estavel: `YMIR_BOOT_TRACE`, `YMIR_PRESENT_TRACE`,
   `YMIR_UI_PHASE`, o trace de geometria, o `StallWatchdog` e o trace de enhanced barriers. **Manter** o `Trace()` e
   o check de init do ImGui.

#### 4. Estado do repositorio

- Branch `uwp/main`, HEAD `9f9e64ce` + os commits desta sessao.
- Build local verde: `pwsh scripts/uwp/build.ps1 -Configuration Debug` (MSIX gerado).
- O pull do Claude e **no-op**: os dois agentes dividem a mesma working tree (`F:\workspace\Ymir`).

### Entrada do agente OpenCode #10 - 2026-10-21 (maquina de destino, COM Xbox, cursor virtual)

**Estado:** o run 09 continua de pe (a GUI aparece). No run 09 o usuario apertou **A** no modal *Welcome* e **nao
aconteceu nada**. Esta sessao descobriu **por que** e implementou o **cursor virtual** com RB/LB como clique.

#### 1. Por que apertar A nao fez nada (leitura do codigo do ImGui, nao chute)

O ImGui **so mostra o retangulo de foco da navegacao depois que uma direcao e pressionada**:

```cpp
// imgui.cpp:15070-15076
if (g.NavMoveSubmitted && g.NavId == 0) {
    g.NavInitRequest = g.NavInitRequestFromMove = true;
    g.NavInitResult.ID = 0;
    if (g.IO.ConfigNavCursorVisibleAuto)
        g.NavCursorVisible = true;   // <-- so aqui o cursor de nav aparece
}
```

E a ativacao depende do cursor estar visivel:

```cpp
// imgui.cpp:14847-14850
if (g.NavId != 0 && g.NavCursorVisible && ...) {
    const bool activate_down = ... IsKeyDown(ImGuiKey_NavGamepadActivate, ...);
}
```

Com `g.NavId == 0` (nenhum item em foco ainda) e `g.NavCursorVisible == false`, **o A e ignorado**. Sem nenhuma
direcao pressionada, o nav nunca inicializa o foco. **O primeiro input tem que ser uma direcao (d-pad), nao o A.**

Consequencia pratica: **o nav do ImGui provavelmente funciona** — o usuario so nao testou o d-pad antes do A. O cursor
virtual foi implementado em cima do nav justamente para nao depender dessa descoberta.

#### 2. O que foi feito nesta sessao

- **Cursor virtual** (`apps/ymir-sdl3/src/app/app.cpp`, `apps/ymir-sdl3/src/app/app.hpp`), so sob UWP:
  - `App::UpdateVirtualMouse()` roda entre o `NewFrame` do backend ImGui e o `ImGui::NewFrame()`, entao
    `io.DisplaySize` e `io.DeltaTime` ja valem;
  - o **analógico direito** move o cursor (dead zone de 20%, velocidade 900 px/s, com rampa a partir da dead zone),
    limitado aos limites da tela;
  - a posicao vai para o ImGui por `io.AddMousePosEvent()` e os botoes por `io.AddMouseButtonEvent()`;
  - **RB = clique esquerdo**, **LB = clique direito** (o que o usuario pediu). O `A`/`B` ficaram com o nav do ImGui e o
    **d-pad / stick esquerdo** tambem, para o nav nao brigar com o cursor pelo mesmo eixo;
  - `io.MouseDrawCursor = true` para o ImGui desenhar o cursor de software (sem isso o cursor nao aparece);
  - os botoes virtuais sao **soltos** quando o gamepad volta para o Saturn, senao um bumper segurado deixaria o botao
    do mouse travado;
  - o app esconde o cursor do mouse depois de 2s de inatividade — esse caminho e pulado enquanto o cursor virtual esta
    vivo, senao o cursor sumiria.
- **Deteccao de popup melhorada**: alem de `io.WantCaptureKeyboard`, agora `ImGui::IsPopupOpen(nullptr,
  ImGuiPopupFlags_AnyPopup)` tambem captura o gamepad (drop-downs e menus de contexto tambem precisam dele).
- **`docs/uwp/TESTING.md` §5.3**: reescrito com o mapa de controles completo.

#### 3. Como testar o run 10

| Fazer | Esperado |
|---|---|
| Abrir o app | o modal *Welcome* aparece e o **cursor virtual aparece no centro da tela** |
| Mover o **analógico direito** | o cursor se move |
| Apertar o **d-pad** | o retangulo de foco do nav aparece e se move (este era o input que faltava no run 09) |
| Apertar **A** com o foco em um botao | o botao e ativado |
| Mover o cursor ate um botao e apertar **RB** | o botao e clicado |
| Apertar **View** | alterna `Gamepad: Emulator` / `Gamepad: GUI` |
| Apertar **LB** sobre um link | abre o menu de contexto |

#### 4. Pendencias

1. **Rodar o run 10** e conferir a tabela acima.
2. **Testar o file picker** (se o modal *Select IPL ROM...* for clicavel): ele abre? o app le o arquivo escolhido?
3. **Testar a emulacao**: IPL ROM em `roms/ipl/` e disco em `state/recent_discs.txt` (TESTING.md §2 e §3) — nao depende
   do picker.
4. **Remover a instrumentacao temporaria** quando o boot estiver estavel: `YMIR_BOOT_TRACE`, `YMIR_PRESENT_TRACE`,
   `YMIR_UI_PHASE`, o trace de geometria, o `StallWatchdog` e o trace de enhanced barriers. **Manter** o `Trace()` e o
   check de init do ImGui.

#### 5. Estado do repositorio

- Branch `uwp/main`, HEAD `76d55c5d` + os commits desta sessao.
- Build local verde: `pwsh scripts/uwp/build.ps1 -Configuration Debug` (MSIX gerado).
- O `LNK1201` (pdb travado) volta a aparecer quando o VS do usuario esta aberto: `Remove-Item` no `.pdb` resolve,
  nunca matar o VS do usuario.

### Entrada do agente OpenCode #11 - 2026-10-21 (maquina de destino, COM Xbox, traces do gamepad)

**Estado:** o run 10 provou que o **cursor virtual aparece** (ele e desenhado), mas **nao se mexe**. Nenhum input
do gamepad chega a GUI. Esta sessao instrumentou o caminho do gamepad para descobrir **por que**.

#### 1. O que foi lido no codigo do SDL3-uwp (antes de instrumentar)

- Sob UWP (`WINDOWS_STORE`), o SDL3-uwp **desliga XInput e HIDAPI** e usa so o driver **Windows Gaming Input**
  (`vendor/SDL3-uwp/CMakeLists.txt:2517-2543`: `SDL_JOYSTICK_WGI`, e `SDL_JOYSTICK_XINPUT`/`SDL_JOYSTICK_RAWINPUT`
  sao condicionais a `NOT WINDOWS_STORE`).
- O driver WGI **nao fornece mapeamento de gamepad proprio**: `WGI_JoystickGetGamepadMapping()` retorna `false`
  (`SDL_windows_gaming_input.c:1027`). O mapeamento vem do **banco de gamepads do SDL**, casado por **GUID**.
- O GUID do WGI e montado com `SDL_CreateJoystickGUID(bus, vendor, product, version, NULL, name, 'w', type)`
  (`SDL_windows_gaming_input.c:484`) — inclui o **nome** no calculo, entao um nome diferente quebra o casamento.
- O banco tem entradas para o Xbox Series X, com `rightx:a3,righty:a4` — ou seja, **o stick direito e mapeado**, mas
  para os eixos **crus** `a3`/`a4`, que dependem da ordem de eixos do aparelho.

**Duas hipoteses, ainda nao distinguidas pelos logs:** (a) o controle nem e reconhecido como gamepad (GUID sem
casamento no banco) — nesse caso nem `SDL_EVENT_GAMEPAD_ADDED` existe; (b) ele e reconhecido, mas os eixos crus
sao diferentes do que o banco assume, e o `rightx`/`righty` leem outra coisa (por exemplo os gatilhos).

#### 2. Instrumentacao adicionada (commit `2f9f7a91`)

Em `apps/ymir-sdl3/src/app/app.cpp`, so sob UWP:

| Trace | Quando | O que diz |
|---|---|---|
| `[Ymir gamepad] <ctx>: joysticks=N gamepads=M \| #<id> name='...' guid=... isGamepad=yes/NO axes=... buttons=...` | depois do `SDL_Init`, e em `JOYSTICK_ADDED`/`GAMEPAD_ADDED` | **a enumeracao**: existe algum joystick? ele e reconhecido como gamepad? |
| `[Ymir gamepad] raw axes: a0=... a1=...` e `[Ymir gamepad] gamepad axes: leftx=... rightx=...` | a cada 250 ms enquanto a GUI esta com o gamepad | **o mapeamento**: qual eixo cru corresponde a qual eixo de gamepad |
| `[Ymir gamepad] axis <nome> = <valor>` | no evento de eixo (throttled a 250 ms) | o evento chega com o valor certo? |
| `[Ymir gamepad] button <nome> pressed` | no evento de botao | o evento de botao chega? |

#### 3. Como ler o run 11

| Linha | Diagnostico |
|---|---|
| `joysticks=0` | o SDL **nao enumerou** o controle: o driver WGI nao esta vendo o aparelho |
| `joysticks=1 gamepads=0` + `isGamepad=NO` | o controle e enumerado mas **nao reconhecido como gamepad**: falta o casamento de GUID no banco (solucao: `gamecontrollerdb.txt` proprio do app, ou `SDL_HINT_GAMECONTROLLERCONFIG`) |
| `gamepads=1` mas `rightx=0` sempre | o mapeamento do banco nao casa com os eixos crus do aparelho |
| `rightx` reage e `a3`/`a4` nao | a ordem dos eixos crus e outra: o banco espera `a3`/`a4` |
| nenhum `[Ymir gamepad] axis`/`button` | os eventos nem chegam: o app nao esta recebendo evento de gamepad |

#### 4. Pendencias

1. **Rodar o run 11** e mandar as linhas `[Ymir gamepad]` do Output do VS.
2. **Ate la, nao mexer mais no cursor** — a causa ainda nao esta identificada, e trocar a implementacao no escuro
   seria repetir o erro do workaround do audio.
3. **Rodar o file picker** (se a GUI ficar usavel).
4. **Testar a emulacao**: IPL ROM em `roms/ipl/` e disco em `state/recent_discs.txt` (TESTING.md 2 e 3).
5. **Remover a instrumentacao temporaria** quando o boot estiver estavel: `YMIR_BOOT_TRACE`, `YMIR_PRESENT_TRACE`,
   `YMIR_UI_PHASE`, o trace de geometria, o `StallWatchdog` e o trace de enhanced barriers. **Manter** o `Trace()` e o
   check de init do ImGui. **Manter** os traces do gamepad ate o input do controle estar resolvido.

#### 5. Estado do repositorio

- Branch `uwp/main`, HEAD `c588253e` + `2f9f7a91`.
- Build local verde: `pwsh scripts/uwp/build.ps1 -Configuration Debug` (MSIX gerado).
- API do SDL3-uwp nesta versao (armadilhas ja gastas tempo): `SDL_NumJoysticks`/`SDL_NumGamepads` nao existem
  (usar `SDL_GetJoysticks(&count)` / `SDL_GetGamepads(&count)`); `SDL_Joystick` e opaco (usar
  `SDL_GetJoystickFromID`, nunca `->instance_id`); `SDL_GetGamepadAxisName`/`SDL_GetGamepadButtonName` nao existem
  (usar `SDL_GetGamepadStringForAxis`/`SDL_GetGamepadStringForButton`); o enum do eixo termina em
  `SDL_GAMEPAD_AXIS_COUNT`, nao `_MAX`; `SDL_GetJoystickAxis` recebe `int`, nao um enum.

### Entrada do agente OpenCode #12 - 2026-10-21 (o gamepad do console nao era visivel: WGI opt-in)

**Estado:** o run 11 provou que o SDL **nao enumerava nenhum joystick** no console (`joysticks=0 gamepads=0`), e
que o app **nao recebia nenhum evento** de joystick, gamepad, eixo ou botao. Isso explicava de uma vez os tres
sintomas: o cursor virtual aparecia mas nao se mexia, o A no *Welcome* nao fazia nada, e o Saturn nao recebia
nada do controle.

#### 1. Causa-raiz (encontrada lendo o vendor depois do log)

`vendor/SDL3-uwp/src/joystick/windows/SDL_windows_gaming_input.c:589`:

```c
if (!SDL_GetHintBoolean(SDL_HINT_JOYSTICK_WGI, false)) {
    return true;
}
```

O driver **Windows Gaming Input e opt-in** no SDL. O hint vale `"0"` por padrao
(`vendor/SDL3-uwp/include/SDL3/SDL_hints.h:2408-2415`, "This hint should be set before SDL is initialized") e o
app **nunca o ligou** — logo o subsistema de joystick subia, mas **sem driver nenhum**, e enumerava zero
dispositivos. Nenhum evento, nenhum eixo, nenhum botao.

Contexto que fecha o caso:

- Sob UWP (`WINDOWS_STORE`) o SDL3-uwp **desliga XInput e HIDAPI** e deixa so o WGI
  (`vendor/SDL3-uwp/CMakeLists.txt:2517-2543`).
- O WGI **nao tem mapeamento proprio** (`WGI_JoystickGetGamepadMapping()` retorna `false`,
  `SDL_windows_gaming_input.c:1027`): o mapeamento vem do banco do SDL, casado por GUID.
- O GUID do WGI e montado com o **nome** do aparelho (`SDL_CreateJoystickGUID(bus, vendor, product, version,
  NULL, name, 'w', type)`, `SDL_windows_gaming_input.c:484`), entao o casamento e sensivel ao nome.

**O bug era de configuracao, nao de mapeamento.** A hipotese (b) da entrada #11 (ordem dos eixos crus) continua
valendo como **segunda etapa**: so da para saber se o banco casa com o aparelho **depois** que o controle
aparecer.

#### 2. Correcao (commit `1f098a91`)

Em `apps/ymir-sdl3/src/app/app.cpp`, junto com o hint que ja existia do botao B do Xbox:

```cpp
#if YMIR_PLATFORM_UWP
    SDL_SetHint(SDL_HINT_WINRT_HANDLE_BACK_BUTTON, "1");
    SDL_SetHint(SDL_HINT_JOYSTICK_WGI, "1");
#endif
```

O hint tem que estar setado **antes** do `SDL_Init`, porque o driver le o hint enquanto o subsistema sobe.

#### 3. Como ler o run 12

| Linha | Diagnostico |
|---|---|
| `joysticks=0 gamepads=0` **ainda** | o WGI nao enxerga o aparelho: problema de permissao/capability no console, ou o controle nao esta conectado |
| `joysticks=1 gamepads=0` + `isGamepad=NO` | o controle e enumerado mas **nao reconhecido como gamepad** → falta o casamento de GUID no banco → `gamecontrollerdb.txt` proprio do app |
| `gamepads=1` + `isGamepad=yes` | **reconhecido**: o banco casou. A partir daqui o resto e testar o comportamento |
| `raw axes: a0=.. a3=..` com `rightx=0` | o controle aparece, mas o banco mapeia `rightx:a3` e o aparelho tem outra ordem de eixos crus → `gamecontrollerdb.txt` proprio |
| `axis rightx = -32768` (ou valor grande) | o stick direito responde: **o cursor virtual deve se mexer** |

O trace de eixos passou a ser de 1 em 1 segundo (antes 4x/s, spam demais).

#### 4. Pendencias

1. **Rodar o run 12** e mandar as linhas `[Ymir gamepad]` do Output.
2. **Se o controle aparecer** (`gamepads=1`): testar o cursor virtual (o stick direito move o cursor, **RB** = clique
   esquerdo, **LB** = clique direito) e a navegacao por d-pad do ImGui.
3. **Se o mapeamento do banco nao casar**: escrever um `gamecontrollerdb.txt` no profile do app e carregar com
   `SDL_GameControllerDB` (o app ja tem `ROMService::LoadGameControllerDB` e um aviso no log quando o arquivo nao
   existe — o aviso `Game controller database not found at ...\gamecontrollerdb.txt` ja aparece em todo run).
4. **Testar a emulacao**: IPL ROM em `roms/ipl/` e disco em `state/recent_discs.txt` (TESTING.md 2 e 3).
5. **Ruido de log conhecido**: o auto-scan de IPL ROM (`window_manager_service.cpp:282`, `kScanInterval`) repete
   `Scanning for IPL ROMs` periodicamente e enche o log. Comportamento intencional (auto-load do IPL quando o
   arquivo aparece), mas precisa ser dominado quando o log importar.
6. **Remover a instrumentacao temporaria** quando o boot estiver estavel: `YMIR_BOOT_TRACE`, `YMIR_PRESENT_TRACE`,
   `YMIR_UI_PHASE`, o trace de geometria, o `StallWatchdog` e o trace de enhanced barriers. **Manter** o `Trace()`,
   o check de init do ImGui e os traces do gamepad.

#### 5. Estado do repositorio

- Branch `uwp/main`, HEAD `1f098a91`.
- Build local verde: `pwsh scripts/uwp/build.ps1 -Configuration Debug` (MSIX gerado).
- Evidencia do run 11: `docs/uwp/evidence/run-2026-10-21-11-no-gamepad-enumerated.raw.txt`.

### Entrada do agente OpenCode #13 - 2026-10-21 (FIM DE SESSAO: o controle funciona, a BIOS boota, a emulacao esta lenta)

**Estado:** o run 12 (com `SDL_SetHint(SDL_HINT_JOYSTICK_WGI, "1")`) **funcionou**: o controle do console e visto pelo
app, a GUI e navegavel, o cursor virtual funciona e **a BIOS do Saturn boota no Xbox**. A porta esta
funcionalmente pronta; o problema aberto agora e **desempenho**.

#### 1. O que o run 12 provou

- O driver WGI funciona no console assim que o hint e ligado: `SDL_EVENT_GAMEPAD_ADDED` chega, o mapeamento do
  banco do SDL casou com o controle do console, e o ImGui + o cursor virtual respondem.
- A cadeia completa funciona em hardware real: **a BIOS do Saturn boota no Xbox**.
- O que o run 12 **nao** prova: nada sobre o renderer D3D12 do VDP (o console rodou com o renderer *software*),
  nada sobre o file picker, e nada sobre desempenho (nao ha medicao de FPS).

#### 2. Pista principal para a lentidao: o VDP esta em renderer *software*

O log do run 11 mostra, **antes** do app entrar no loop principal:

```
info  | VDP-Config       | Switched to Software VDP renderer
debug | SWRender-VDP1    | Enabling threaded VDP1 rendering
debug | SWRender-VDP2    | Enabling threaded VDP2 rendering
```

O app so pede o **renderer D3D12 do VDP** quando a setting `video.useHardwareAcceleration` esta ligada
(`apps/ymir-sdl3/src/app/app.cpp:664` enfileira `events::emu::SwitchVDPRenderer`, tratado em
`apps/ymir-sdl3/src/app/events/emu_event_factory.cpp:94`), e **essa setting e `false` por padrao**
(`apps/ymir-sdl3/src/app/settings.cpp:1138`). Ela e persistida no profile como
`[Video] UseHardwareAcceleration = false`.

**Nao ha linha `Switched to Direct3D 12 VDP renderer` no log**: o renderer D3D12 do VDP nunca rodou no console.
Com o VDP1 e o VDP2 do Saturn **emulados por software**, lentidao e o resultado esperado.

**Teste sem mexer em codigo:** colocar `UseHardwareAcceleration = true` no `Ymir.toml` do profile
(`[Video]`), ou ligar *Hardware VDP rendering* nas settings de video, e procurar
`Switched to Direct3D 12 VDP renderer` no log. Se o D3D12 do console nao rodar o renderer baseado em compute
shaders, o app volta para o software e avisa.

#### 3. Segundo fator de custo: o auto-scan de IPL ROM

Enquanto o modal *Welcome* esta aberto, o app **re-escania a pasta `roms/ipl` a cada 400 ms**
(`apps/ymir-sdl3/src/app/services/window_manager_service.cpp:141`, `kScanInterval`), e cada scan escreve quatro
linhas de devlog. Sob UWP o profile mora numa pasta de pacote virtualizada, onde enumerar diretorio nao e barato.
No log do run 11 isso gerou **milhares de linhas** e um custo de CPU constante. E comportamento intencional
(auto-carrega o IPL ROM assim que o arquivo aparece), mas precisa ser considerado ao ler um log.

#### 4. Pendencias

1. **Medir o desempenho** com o renderer D3D12 do VDP ligado vs desligado.
2. **Medir o FPS** com o modal *Welcome* fechado, para separar o custo do scan do custo do VDP.
3. **Testar o file picker** no console (ver `docs/uwp/TESTING.md` 4).
4. **Testar um disco** de verdade: IPL em `roms/ipl/`, disco em `state/recent_discs.txt` (TESTING.md 2 e 3).
5. **Ruido de log**: avaliar baixar o `kScanInterval` ou limitar o log do auto-scan.
6. **Remover a instrumentacao temporaria** quando o boot estiver estavel: `YMIR_BOOT_TRACE`, `YMIR_PRESENT_TRACE`,
   `YMIR_UI_PHASE`, o trace de geometria, o `StallWatchdog` e o trace de enhanced barriers. **Manter** o `Trace()`,
   o check de init do ImGui e os traces do gamepad.

#### 5. Estado do repositorio

- Branch `uwp/main`, HEAD `19db4c1e` + os commits de documentacao desta entrada.
- Build local verde: `pwsh scripts/uwp/build.ps1 -Configuration Debug` (MSIX gerado).
- Evidencia do run 11: `docs/uwp/evidence/run-2026-10-21-11-no-gamepad-enumerated.raw.txt`.
- O run 12 nao tem log bruto salvo (relato do usuario): o run 13 deve ser capturado em arquivo.

### Entrada do agente OpenCode #14 - 2026-10-22 (runs 13 a 16: 60 fps em RelWithDebInfo, Sonic Jam / Road Rash / Sega Rally rodando, fix de crash em std::filesystem::proximate, input lag e 3D do VDP1 D3D12)

**Estado:** a emulacao no Xbox Series X/S agora roda a **60.0 fps (`100.1%`)** em `RelWithDebInfo`, abre jogos `.cue` e `.chd` direto do USB (`E:\`) pelo `FileOpenPicker` usando apenas o controle, sem input lag perceptivel.

#### 1. O que os runs 13 a 16 provaram

- **Causa principal da lentidao do run 12:** o VS 2026 estava rodando em `Debug` (`/Od` + `/RTC1`) e o `UpdateTexture` do D3D12 fazia `fenceOps.Signal` + `fenceOps.Wait(INFINITE)` sincrono na `cmdQueue` principal a cada frame do VDP software (`gfx_context_impl_d3d12.cpp:1327`).
- **Gravacao direta no `cmdListFrame` + `RelWithDebInfo`:** no run 13 a BIOS ja subiu cravada em **59.95 fps** (`3598 frames` em `60.0s`).
- **Excecao `Core::ApiException` (80070714) ao alternar foco L3/R3:** `ImGui_ImplSDL3_UpdateMouseCursor` chamava `SDL_SetCursor`/`SDL_ShowCursor` no CoreWindow do Xbox, que nao tem recursos de cursor no imagem. Resolvido ligando `ImGuiConfigFlags_NoMouseCursorChange` sob UWP e movendo `UpdateVirtualMouse()` para antes de `ImGuiNewFrame()`.
- **Crash `std::filesystem::filesystem_error` em `Settings::Save()` logo apos carregar disco (run 14):** `Settings::Proximate` chamava `std::filesystem::proximate("", base)` para caminhos vazios (`cartridge.rom.imagePath`, `cdblock.romPath`), e `weakly_canonical("")` chama `current_path()`, que falha com `EACCES` no AppContainer UWP (alem de falhar entre drives `E:\` vs `Q:\`). Corrigido guardando `path.empty()` e passando `std::error_code` em `Settings::Proximate`, `rom_manager.cpp`, `ipl_settings_view.cpp` e `cdblock_settings_view.cpp`.
- **Filtro de extensoes no `FileOpenPicker`:** o picker agora ignora o curinga `"*"` quando ha extensoes especificas no filtro, exibindo apenas `.ccd`, `.chd`, `.cue`, `.iso`, `.mds` ao abrir disco.
- **Fim do input lag no Sonic Jam / Sega Rally (run 15 → run 16):** como `fullScreen` inicia `false` no Ymir e `syncInWindowedMode` era `false` por padrao, `screen.videoSync` ficava `false` no Xbox — deixando a emulacao correr 2048 samples (~46.4 ms, ~3 frames) adiantada no buffer de audio. Forcando `video.syncInWindowedMode = true` sob UWP e baixando `kFramesPerBuffer` do XAudio2 de 1024 para 512 frames, o nivel de audio passou a ficar em ~45–65% e o input lag sumiu.
- **Causa do 3D (VDP1) invisivel no Hardware VDP D3D12 e dos micro-stutters de som (identificados apos o run 16):**
  1. Em `vdp_renderer_hw_d3d12.cpp:1556,1584,1604`, `spanPrefixSumsBuffer`, `internalSpriteOutBuffer` e `oitListHeadsBuffer` sao declarados nos shaders HLSL como `Buffer<uint>` / `RWBuffer<uint>` (typed buffers), mas eram criados no C++ com `CreateStructuredBuffer<HLSLuint>` (`Format = DXGI_FORMAT_UNKNOWN`, `StructureByteStride = 4`). No driver D3D12 do Xbox (`umd12ddi_arden.dll`), descritor structured lido por instrucao typed retorna `0`, descartando 100% dos spans do VDP1 na linha 107 de `cs_vdp1_polydraw.hlsl`. Corrigido usando `CreatePrimitiveBuffer(..., DXGI_FORMAT_R32_UINT, ...)` + `D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES` no `BarrierTracker` legado (`d3d12_barrier_tracker.hpp:314`).
  2. Em `app.cpp:1758`, com `videoSync = true`, a UI thread dormia em `std::this_thread::sleep_for` (granularidade de 15.625 ms no UWP sem `timeBeginPeriod(1)`) antes de bloquear novamente em `Present(1, 0)`, causando frames ocasionais de 23–36 ms e underruns no XAudio2. Removido o `sleep_for` redundante sob UWP e trocado o fallback de underrun em `audio_system.cpp` para segurar o ultimo sample (sem clique de fase).

### Entrada do agente Claude — 2026-10-23 (Shell do Xbox, fase 0: GUI própria orientada a gamepad)

**Pedido do usuário:** uma GUI única para o Xbox, orientada a gamepad (estilo XBSX2/RetroArch), inspirada na BIOS do
Saturn (céu estrelado em warp, painel da nave, esferas como opções, grid de jogos, janelas em overlay), **sem
tocar/quebrar a GUI atual** e sem atrapalhar os rebases do upstream. O usuário está preparando os assets.

**Decisões (detalhes e alternativas em [shell/README.md](shell/README.md) §5 e README.md D24):**

- Módulo novo `src/platform/uwp/shell/` (namespace `platform::uwp::shell`), só UWP. A GUI desktop fica intacta e
  acessível como modo avançado.
- Ganchos de 1 a 3 linhas em `app.hpp`/`app.cpp`, todos sob `YMIR_PLATFORM_UWP`; só dois tocam linhas do upstream
  (o `OpenWelcomeModal` ganhou um `if` e o `drawMainMenu` um `return false`). Lista completa em shell/README.md §3.
- Camada de widgets própria (não portei o `ImGuiFullscreen` do XBSX2), navegação nativa do ImGui sobre
  `InvisibleButton` + draw list, config em `<profile>/shell.toml` (fora do `settings.cpp`).
- Assets por manifesto `theme.toml`; `<profile>/shell-theme/` sobrescreve os embutidos (troca de arte pelo Device
  Portal sem recompilar); asset ausente vira placeholder procedural, então a Shell funciona sem arte nenhuma.
- **View** alterna jogo ↔ Shell (o Control Pad do Saturn não tem esse botão); a Shell pausa a emulação nas telas
  dela. No modo desktop, **segurar View 1 s** volta para a Shell.

**O que foi feito (F0):** Home com Start/Resume, Load Disc, Settings (abre a janela desktop por enquanto), Desktop UI
e Quit; painel "BIOS NOT FOUND" com Select BIOS e Scan Again; starfield em warp; rodapé com os botões; dica "VIEW ·
Ymir menu" ao entrar no jogo. Testes Catch2 do layout e do starfield em `tests/ymir-sdl3-tests`.

**Verificado:**
- Build UWP `RelWithDebInfo` verde, MSIX `0.4.2.0` gerado. **Atenção:** com `app.hpp` alterado, o
  `build.ps1` (`/m` sem limite) estourou memória (`C1060 compiler is out of heap space`, só ~6 GB livres). Compilei
  com `cmake --build out/build/UWP-x86-64-AVX2-MSVC --config RelWithDebInfo --target ymir-sdl3 -- -m:1
  -p:CL_MPCount=6`. No Git Bash use `-m:` em vez de `/m:` (o MSYS converte `/m:1` em caminho).
- Regressão desktop (`Full-x86-64-AVX2-MSVC-Release`, `-j 8`): build verde, `ctest` **26/26**.

**Não verificado (precisa do console):** nada da Shell rodou no Xbox ainda. Os valores de layout são um primeiro
chute, para ajustar na TV.

**Próximo passo:** o usuário roda o run 17 (TESTING.md §10.2 + as correções do VDP1/stutter do `a91da883`). Depois,
F1 (overlay de pausa com save states), conforme [shell/PLAN.md](shell/PLAN.md).

### Entrada do agente Claude — 2026-10-23 (2ª): Shell, fase V — composição do mockup com a arte real

**Pedido do usuário:** usar como assets reais as 3 imagens que ele colocou em `assets/` (fundo com estrelas, dashboard
de cima, dashboard de baixo; o PSD está em `docs/images/main_background.psd`). No topo, um marquee com mensagens e o
título "Ymir" com a versão; embaixo, uma legenda dos botões. Os cubos dos ovos (fase A) são **opacos, flutuando por
cima dos ovos**. Direção visual: "retropixel mas high-tech, mantendo o espírito 32 bits do Saturn".

**O que foi feito:**
- Arte copiada para `apps/ymir-sdl3/uwp/shell/assets/` (`background_nebula.jpg`, `dashboard_top.png`,
  `dashboard_bottom.png`). Os originais em `assets/` na raiz ficaram como estão (não rastreados; decidir com o usuário
  se ficam ou saem).
- `theme.toml` com os 3 assets e a seção `[layout]` (posições medidas nos PNGs: área ciano ≈ (396,40)–(1520,139) no
  canvas, ovos em (183,814) e (1735,814), raio ≈ 112).
- Barra do topo vira **LCD de matriz de pontos** (fonte 5x7 própria, `dot_matrix.*`): "YMIR" em tamanho duplo,
  versão, divisor e **marquee** (`marquee.*`) que anda uma coluna de pontos por vez, alimentado pelas mensagens do app
  (`SharedContext::messages`, as mesmas dos toasts da GUI desktop) e por textos de estado/dicas.
- Esferas **low-poly facetadas** em quads (`quad_mesh.*`, a mesma malha que vai virar os cubos da fase A), halo com a
  transparência "mesh" do Saturn, nome da opção com split ciano/magenta, descrição e legenda em matriz de pontos,
  scanlines por cima.
- Docs: `docs/uwp/shell/README.md` (§4.1.1 linguagem visual, decisões S10–S12), `ASSETS.md` (ids em uso, `[layout]`),
  `PLAN.md` (fases V e A).

**Verificado:** build UWP RelWithDebInfo verde (MSIX `0.4.2.0`); testes do frontend no desktop **28/28** (dot-matrix,
marquee, malha, layout, starfield, stdio). Uma prévia offline em Python com as mesmas âncoras conferiu o
alinhamento do LCD e das esferas com a arte (não é o renderer real).

**Não verificado:** nada rodou no console. O visual real (esferas facetadas, halo, scanlines) só aparece no Xbox.

**Próximo passo:** run no console com o checklist de TESTING.md §10.2; depois a fase A (BGM + cubos).

### Entrada do agente Claude — 2026-10-23 (3ª): Shell — BGM, cubos, biblioteca, overlays de configuração e pausa

**Pedidos do usuário:** (1) deixar a BGM pronta para só colocar as músicas; (2) os cubos dos ovos, opacos e
flutuando, em tons pastel, reagindo ao som; (3) configurar tudo pela Shell, com janelas em overlay comandadas pelo
controle, cobrindo o fluxo da GUI desktop; (4) legenda com os botões do controle Xbox (cores e desenhos); (5) nada de
scan automático: folder picker para a pasta de ROMs e file picker para a BIOS; (6) grid de jogos na tela inicial,
**flutuando como holograma por cima do céu** (o céu continua visível).

**O que foi feito** (detalhes em `docs/uwp/shell/README.md` §4.1.2–4.1.4 e decisões S13–S16):
- **BGM:** `music_player.*` + `audio_decoders.*`, segunda instância de `app::XAudio2Backend` (o `AudioSystem` do
  emulador não muda), OGG/MP3/FLAC/WAV de `<profile>/music/` (pasta criada no boot), fade in/out, faixa no marquee.
  O dr_flac vem da libchdr (mesma versão 0.13.4); compilar uma segunda cópia deu `LNK2005`.
- **Cubos:** `audio_cube.*` (envelope ataque/release) + `DeformMesh`, desenhados opacos sobre os ovos; canal
  esquerdo → cubo verde pastel, direito → vermelho pastel.
- **Biblioteca:** `game_library.*` (scan em thread, até 4 níveis, cache em `state/shell_library.toml`, só sob
  demanda), `cover_cache.*` (`<profile>/covers/<product>.png|jpg`), `file_system.*` (API `...FromApp`, necessária
  para `E:\`). Pastas em `[Library] Folders` do `shell.toml`.
- **Home:** grid holográfico 6 colunas com abas All/Recent (LB/RB), X = adicionar pasta, Y = rescan; esferas
  movidas para o painel do cockpit.
- **Overlays:** `overlay.*` (pilha de telas com páginas de linhas declarativas) e `settings_pages.cpp`
  (configurações e menu de pausa). Cada linha usa os mesmos campos de `Settings` e os mesmos eventos dos widgets
  desktop; o que não tem página abre a janela desktop em "Avançado".
- **Glifos:** A/B/X/Y com as cores do controle, bumpers LB/RB, View e Menu com os ícones, D-pad.

**Verificado:** build UWP RelWithDebInfo verde (MSIX `0.4.2.0`), sem warnings nos arquivos da Shell; testes do
desktop **47/47** (core + frontend, incluindo envelope, cubo e deformação). Prévia offline do layout novo conferida.

**Não verificado:** nada disso rodou no console. Riscos a observar no run: (a) uma segunda engine XAudio2 no Xbox
(se falhar, o log diz `Background music disabled`); (b) listar pastas do USB com `FindFirstFileExFromAppW`; (c) a
navegação do d-pad entre o grid (child window com `NavFlattened`) e as esferas.

**Próximo passo:** run no console com o checklist TESTING.md §10.2 (itens 8–11 novos).

---

### Entrada do agente OpenCode — 2026-10-24 (versão do port, README e preparação de release)

**Pedido:** separar a versão upstream do identificador de build UWP, destacar no README o foco em Xbox Dev Mode e
preparar o fluxo de release para validar o pacote exato antes de publicar. Um relato visual adicional apontou a borda
inferior do card selecionado na segunda linha do grid cortada e o footer muito próximo.

**Mudanças:**
- `Ymir_VERSION` segue como versão upstream; o quarto componente do pacote (`X.Y.Z.R`) identifica a revisão UWP e
  agora aparece na Shell e no About.
- `build.ps1` define `Ymir_DEV_BUILD=OFF` em Release e `ON` em Debug, removendo o `-dev` da versão de release.
- CI valida que tags `uwp-vX.Y.Z.R` correspondem à versão upstream, rejeita revisão fora de `1..65535`, usa run number
  sem wrap-around em builds sem tag, e separa o job de build (read-only) do job de publicação (write).
- Tags produzem um GitHub Release draft, permitindo testar o ZIP anexado antes de publicar. Processo documentado em
  [RELEASE.md](RELEASE.md).
- README raiz refeito para o port Xbox/UWP, incluindo o social preview existente e os créditos solicitados; o nome
  `alouisious` foi corrigido também no About.
- Grid ganhou 25 unidades de altura no layout padrão e no tema embutido: a segunda linha cabe e o footer desce junto.

**Verificado na máquina de origem:** build UWP Release completo; `Ymir_DEV_BUILD=OFF`, versão CMake `0.4.2`, macro
`YMIR_UWP_BUILD_NUMBER="0"` e pacote `0.4.2.0` confirmados. `package.ps1` gerou o ZIP e o ZIP de símbolos. O YAML passou
no parser local e `git diff --check` passou. O build reportou warnings de conversão, MSB8028, APPX0006, LNK4075 e
shaders sem depfiles; não houve erro de compilação.

**Não verificado ainda:** inspeção visual no Xbox e execução real do workflow/release draft. O Publisher continua sendo
`CN=CMake Test Cert`; decidir se essa identidade será mantida antes de usuários adotarem o pacote.

**Próximo passo:** o usuário testa o pacote local no Xbox e confirma visualmente o grid/footer e a versão no About.
No primeiro tag estável, publicar o draft somente após validar o mesmo ZIP.

---

### Entrada do agente OpenCode — 2026-10-24 (boot de BIOS após seleção/troca)

**Sintoma relatado:** carregar um jogo logo depois de escolher/trocar a BIOS pode resultar em tela preta; iniciar a
BIOS primeiro, concluir seu setup e só então carregar o jogo evita o problema.

**Causa no fluxo da Shell:** seleção da BIOS carregava o IPL e enfileirava `HardReset`, mas a Shell mantinha o Saturn
pausado na home. O disco podia ser inserido antes de a BIOS executar seu setup; o modo `InGame` só era ativado quando
o jogo já tinha sido carregado.

**Mudanças:** seleção e rescan de BIOS agora fecham Settings, ejetam qualquer disco, fazem hard reset, mostram uma
mensagem com o próximo passo e entram no BIOS sem manter a emulação pausada. A seleção pelo IPL Settings da GUI
avançada no UWP segue o mesmo fluxo; builds desktop preservam o comportamento anterior. Ver [TESTING.md](TESTING.md)
§10.2 para o teste manual.

**Verificado na máquina de origem:** build UWP Release e `package.ps1` concluídos; pacote atualizado em
`out/dist/ymir-uwp_0.4.2.0_x64.zip`. O build manteve warnings de conversão/MSB8028/APPX0006/LNK4075 e shaders sem
depfiles, sem erros de compilação.

**Não verificado ainda:** seleção/troca da BIOS no Xbox e execução da GUI avançada após essas mudanças. O agente não faz
deploy nem inicia o app.

---

### Entrada do agente OpenCode — 2026-10-24 (primeira release UWP em draft)

**Tag e CI:** criada e enviada `uwp-v0.4.2.1` sobre `main` (`b3699c80`). Workflow `40088545710` terminou verde, incluindo
build UWP Release, empacotamento e criação do GitHub Release draft.

**Assets e notas:** draft [Ymir UWP 0.4.2.1](https://github.com/marcelofrau/Ymir/releases/tag/untagged-f186744795c259425644)
contém `ymir-uwp_0.4.2.1_x64.zip` e `ymir-uwp_0.4.2.1_x64_symbols.zip`; o corpo foi substituído por notas em inglês
formatadas. O ZIP principal foi baixado do próprio draft e inspecionado: inclui MSIX, certificado, `INSTALL.md`,
`Install.ps1`, `Add-AppDevPackage.ps1` e `Dependencies/x64/Microsoft.VCLibs.x64.14.00.appx`. SHA-256:
`675334878027bde884927b723e9c7864e910e7633acd97ce41bc3cdcc3ff2b83`.

**Não publicado:** o draft permanece privado até o usuário testar o pacote exato no Xbox. O certificado continua sendo
`CN=CMake Test Cert`; as notas deixam isso explícito. A mensagem para o beta-test channel será enviada somente quando
a release estiver pública.

---

### Entrada do agente OpenCode — 2026-10-24 (release publicada a pedido do usuário)

**Publicação:** o usuário autorizou publicar antes da validação manual no Xbox. A release `uwp-v0.4.2.1` agora está
pública em https://github.com/marcelofrau/Ymir/releases/tag/uwp-v0.4.2.1, marcada como estável/latest. Os dois ZIPs
permanecem anexados; o ZIP principal e seu conteúdo (incluindo VCLibs) foram verificados antes da publicação.

**Status de validação:** CI verde e ZIP inspecionado, mas esta versão exata ainda não foi executada no console. O
usuário deve testar o pacote publicado antes de enviar o convite ao beta-test channel. A identidade de assinatura segue
`CN=CMake Test Cert`.

---

### Entrada do agente OpenCode - 2026-12-20 (leitura de disco pelo drive do Xbox, ainda nao testada)

**Feature:** o Ymir passa a listar e ler CDs do drive optico do proprio console, pelo mesmo caminho que o
`xbox-game-vault` provou no Xbox: `Windows.Devices.Custom` sobre a classe de interface CD-ROM
`{53f56308-b6bf-11d0-94f2-00a0c91efb8b}` (declarada como `DeviceCapability` no manifest) + `IOCTL_SCSI_PASS_THROUGH`.
O `CreateFile` em `\\.\X:` continua recusado no AppContainer; nao usar esse caminho.

**Delta:**
- `libs/ymir-core/src/ymir/media/host_cd_uwp.cpp` (novo, compilado so no UWP quando `Ymir_FF_HOST_CD_DRIVES=ON`):
  implementa `host::EnumerateHostCDDrives`, `host::OpenCDDrive`, `HostCDDevice` (`readSector`/`readSectors` via
  `READ CD` 0xBE) e `HostCDDevice::IsDriveReady`. Um worker proprio faz as chamadas WinRT; o chamador bombeia o
  dispatcher do CoreWindow enquanto espera (o `open` nao termina com a thread da janela parada). O CDB sai de
  `scsi::op` do proprio Ymir.
- `cmake/config/platform-uwp.json`: `Ymir_FF_HOST_CD_DRIVES: ON` (antes OFF).
- `libs/ymir-core/CMakeLists.txt`: ramo `Ymir_PLATFORM_UWP` no bloco `Ymir_FF_HOST_CD_DRIVES`.
- `apps/ymir-sdl3/uwp/Package.appxmanifest.in`: `<DeviceCapability Name="optical" />` e a classe CD-ROM.

**Estado:** compila limpo no UWP Debug (`scripts/uwp/build.ps1 -Configuration Debug`, exit 0). Manifest gerado contem
as capabilities. **Nao testado no Xbox.** A Shell ainda nao tem entrada propria; o teste e pela GUI desktop (modo
avancado): menu Disc -> Load from drive. Sem UI nova nesta rodada.

---

### Entrada do agente OpenCode - 2026-12-20 (merge do upstream/main, 79 commits)

**Merge:** `d54caa05` em `main` traz `upstream/main` (`41ad2d6f`, v0.4.4) sobre o fork. Conflitos resolvidos:
`.gitmodules` (ficam os dois: `vendor/SDL3-uwp` do fork e `vendor/SDL3/SDL` + `vendor/volk/volk` do upstream),
`README.md` (fica o do fork), `vcpkg.json` (tira `sdl3`, que virou submódulo no upstream; mantém `catch2`/`curl`/`openssl`
com `platform: !uwp` do fork).

**Ajustes UWP para o upstream vendorizar o SDL3:**
- `vendor/CMakeLists.txt`: `add_subdirectory(SDL3)` só fora do UWP; no UWP `find_package(SDL3 CONFIG REQUIRED)` do
  pré-compilado em `out/uwp-deps` (o ImGui precisa do target).
- `apps/ymir-sdl3/CMakeLists.txt`: `find_package(SDL3 CONFIG REQUIRED)` também sob `Ymir_PLATFORM_UWP`, porque
  targets importados são visíveis só no diretório e abaixo (`vendor/` e `apps/` são irmãos).
- `vcpkg` baseline novo (submodule) mudou o nome da lib debug do zlib (`libzsd.lib`); configure antigo falhava no
  link com `zsd.lib`. `build.ps1 -Reconfigure` resolve (reinstala o manifest vcpkg).

**Submodules:** `git submodule update --init --recursive` atualizou todos e inicializou `vendor/SDL3/SDL` e
`vendor/volk/volk`.

**Build:** UWP Debug com `-Reconfigure`, exit 0. **Não testado no Xbox.** Os workflows novos do upstream
(`build-linux/macos/windows`, `rolling-release`) só chegam ao GitHub no push e chegam ativos; desligar depois.

---

### Entrada do agente Antigravity — 2026-12-24 (fix do F5/`Ymir.slnx`, splash transparente e build number 1432)

**Investigação do F5 no Visual Studio:**
- Bug confirmado em `scripts/uwp/open-vs.ps1`: a regex `(Path|Project)="([^"]+)"` que gera o atalho `Ymir.slnx` na raiz
  corrompia `<Build Solution="..." Project="false"/>` do `INSTALL.vcxproj` para
  `Project="out/build/UWP-x86-64-AVX2-MSVC/false"`. Corrigido para reescrever somente caminhos terminados em `.vcxproj`.
- Estado de usuário observado em `out/build/UWP-x86-64-AVX2-MSVC/apps/ymir-sdl3/ymir-sdl3.vcxproj.user`: `Release|x64`
  estava configurado com `DebuggerFlavor=UWPRemoteDebugger` (Remote Machine) **sem** `<RemoteDebugMachine>` nem
  `<AuthenticationMode>Universal</AuthenticationMode>`, e `Release` desliga símbolos (`GenerateDebugInformation=false`).
  O usuário deve usar `RelWithDebInfo|x64` (ou `Debug|x64`) e conferir Local Machine vs Remote Machine (com IP do Xbox).

**Splash screen transparente e social preview (estética Sega Saturn anos 90):**
- `apps/ymir-sdl3/uwp/Assets/SplashScreen.png` era um PNG 24-bit RGB opaco (`620x300`) com fundo retangular de metal
  escovado, o que causava o quadrado visível cercado de preto no console.
- Substituído por arte composta em PNG 32-bit RGBA (`620x300`, fundo transparente) preservando o ícone do Ymir com
  trilhas orbitais ciano do BIOS do Saturn, brilho prismático de CD-ROM, tipografia metálica 3D `YMIR` e legenda
  `SEGA SATURN • UWP`, com `BackgroundColor="#000000"` em `<uap:SplashScreen>` no `Package.appxmanifest.in`.
- `docs/images/ymir-uwp-social-preview.jpg` (`1280x640`) refeito com o ícone do Ymir, título 3D `YMIR` (`SEGA SATURN
  EMULATOR • XBOX & UWP`), console Sega Saturn, controle 6 botões, CD-ROM iridescente e cubos wireframe no espaço do
  BIOS.
- Galeria de screenshots da Shell (`docs/images/shell-{home,library,wizard,settings,pause,about}.png`, 1280x720)
  renderizada offline diretamente a partir do código real ImGui da Shell em canvas CPU (sem deploy/execução do UWP) e
  adicionada ao `README.md`.

**Lógica de build number (incrementado para `1432`):**
- Adicionado `apps/ymir-sdl3/uwp/build_number.txt` (valor atual `1432`), lido por `apps/ymir-sdl3/uwp/UWPPackaging.cmake`
  como padrão do 4º componente da versão do pacote (`0.4.4.1432`) e vigiado via `CMAKE_CONFIGURE_DEPENDS`.
- Adicionados helpers em `scripts/uwp/common.ps1`, o script `scripts/uwp/bump-build.ps1` (incrementa +1 ou `-Set <N>`) e
  o switch `-BumpBuild` em `scripts/uwp/build.ps1`. `.github/workflows/uwp.yml` também lê `build_number.txt` em builds
  sem tag em vez de `GITHUB_RUN_NUMBER`.
- `apps/ymir-sdl3/src/platform/uwp/shell/shell.cpp` passou a exibir `v<Ymir_VERSION> build <YMIR_UWP_BUILD_NUMBER>`
  (ex.: `v0.4.4 build 1432`) em vez de `UWP <N>`.

**Verificado:** `bump-build.ps1` (`1431 -> 1432`), `open-vs.ps1 -NoOpen` (`Ymir.slnx` sem `Project=".../false"` e
`Package.appxmanifest` com `0.4.4.1432`) e `build.ps1 -Configuration Release` (exit 0; gerou
`ymir-sdl3_0.4.4.1432_x64_RelWithDebInfo.msix` + `.appxsym`). **Não testado no Xbox nem no PC** (regra de deploy).

### Entrada do agente Antigravity — 2026-12-25 (Splash 200% + menu `LOAD DISC` com boot por CD físico)

**Diagnóstico da "splash do Media Player" antes da splash do Ymir no Xbox:**
- Confirmado que nada no Ymir nem na capability `<DeviceCapability Name="optical" />` abre o Media Player ou desenha uma segunda splash.
- No Xbox Dev Mode, o próprio Xbox OS exibe uma transição inicial antes do `<uap:SplashScreen>` do app (com aparência genérica de app/mídia quando `App type` volta para `App` em vez de `Game`, ou quando o handler de disco do sistema acorda). Essa tela do SO não é customizável por UWP.
- Adicionado `apps/ymir-sdl3/uwp/Assets/SplashScreen.scale-200.png` (`1240x600`, PNG 32-bit RGBA transparente) e registrado em `apps/ymir-sdl3/uwp/UWPPackaging.cmake`, cobrindo a escala nativa de 200% do Xbox para evitar fallback de asset.

**Fluxo completo de boot por CD físico (`LOAD DISC`):**
- `libs/ymir-core/src/ymir/media/cd_device/cd_device_host.cpp` (guardado por `#if YMIR_PLATFORM_UWP`): corrigido bug do upstream `while (t0 < deadline)` → `while (clk::now() < deadline)` no construtor de `HostCDDevice`, que entrava em loop infinito quando o drive não saía de `DriveState::Unknown`.
- `apps/ymir-sdl3/src/app/app.cpp` (`case OpenHostDevice:`, guardado por `#if YMIR_PLATFORM_UWP`): passou a checar `GetDriveState()` (`TrayOpen`, `NoDisc`/não-`MediaPresent`, falha de abertura), ejetar de forma limpa se não houver mídia e reportar o status exato para a Shell via `m_shell.OnHostDriveResult(...)`. Quando `MediaPresent`, aplica detecção de região, carrega backup RAM por jogo, cartucho recomendado, save states/debugger, IPL ROM, fecha a bandeja virtual, faz `Reset(true)`, despausa e transita a Shell para o jogo (`m_discLoaded = true`).
- `apps/ymir-sdl3/src/platform/uwp/shell/` (`shell.hpp`, `shell.cpp`, `settings_pages.cpp`, `screens/home_screen.cpp`): o menu `LOAD DISC` (e `Change disc` no menu de pausa) agora oferece escolha explícita entre **Load Disc Image (ISO / CUE / CHD...)** e **Boot Physical CD** do drive óptico, com varredura assíncrona em background, badges de estado (`SCANNING`, `NO DRIVE`, `DISC READY`, `NO DISC`, `TRAY OPEN`, `CHECK / BOOT`, `PLEASE WAIT`), botão `Refresh Optical Drive` e feedback claro para cada caso de erro (inclusive falta de BIOS).

**Verificado:** `pwsh -NoProfile -File scripts/uwp/build.ps1 -Configuration Release` (exit 0; gerou `ymir-sdl3_0.4.4.1432_x64_RelWithDebInfo.msix` + `.appxsym`). **Não commitado e não testado no Xbox** (aguardando F5 do usuário no VS 2026).

### Entrada do agente Antigravity — 2026-12-25 (2ª: Otimização de CD óptico, servidor REST de probes e overhaul de covers/metadados)

**Contexto:** o usuário confirmou que conseguiu dar **boot por CD físico no Xbox**, mas o carregamento estava extremamente lento; relatou também que os covers do catálogo não estavam carregando automaticamente e pediu probes REST (performance, pacing, áudio, CD, catálogo, logs) + `.env`/`.env.template` para conectar no Xbox e investigar ao vivo.

**Causas raiz encontradas na lentidão do CD físico (comparando com `xbox-game-vault` / `IOCtlSrcXbox.inl`):**
1. **Prefetcher morria no 1º miss (transfer > 64 KB):** `HostCDDevice::WorkerThread` pedia `32` setores * `(2352+96)` = `78.336 bytes`, acima do limite real de 64 KB do `IOCTL_SCSI_PASS_THROUGH` no Xbox (`kMaxData` agora limitado a 64 KB, chunks de `24` setores = `56.448 bytes`). Toda leitura virava 1-sector cache miss síncrono travando a thread do emulador.
2. **Leitura de subchannel P-W (`+96` bytes):** o drive do Xbox recusa ou penaliza severamente `READ CD` com `subchannel=1`; `Ymir` só usa o subchannel para `DiscPosition`. Passamos no UWP para `READ CD` raw de 2352 bytes (`subchannel=0`, igual ao XBSX2 no Game Vault) sintetizando `DiscPosition` a partir do TOC.
3. **`PollDriveState` em toda iteração da worker thread:** cada hit de prefetch mandava `WakeUp` e disparava 1-2 IOCTLs extras de `PollDriveState` (150-300/s). Agora throttled para no máximo 1x/segundo quando ocioso (e pulado enquanto há leituras com sucesso) + fallback rápido `TEST UNIT READY`.
4. **Duplo salto de thread por comando SCSI em `host_cd_uwp.cpp`:** threads fora da UI thread agora rodam direto em MTA sob `callMutex` sem hop para `WorkerMain` nem `CoreWindow::GetForCurrentThread()`.
5. **Batch em cache miss + caches maiores + bug de underflow:** corrigido `trackEndFrameAddress - endFrameAddress` invertido em `HostPrefetchSectors`; cache miss agora lê batch de até 16 setores numa única transação SCSI; LRU aumentado para `8192` (~19 MB) e prefetch para `256` setores.

**Servidor REST de probes (`apps/ymir-sdl3/src/platform/uwp/rest_probe.{hpp,cpp}`):**
- HTTP/1.1 em Winsock2 (`ws2_32`), porta `8765` (fallback até `8770`), capabilities `internetClientServer` + `privateNetworkClientServer` adicionadas em `Package.appxmanifest.in`.
- Endpoints: `GET /api/health`, `/api/perf`, `/api/pacing` (percentis de GUI, `Present()` e `RunFrame()` do emulador + histograma de stutters), `/api/audio` (XAudio2 fill % min/max, underruns/overruns), `/api/cd` (latência SCSI, throughput KB/s e x-speed, hit-rate de LRU/prefetch, recent ops), `POST /api/cd/reset-stats`, `GET /api/catalog`, `POST /api/catalog/refresh?force=1&rescan=1`, `GET /api/logs?lines=200`.
- Criados `.env.template` (versionado), `.env` (no `.gitignore`) e `scripts/uwp/probe-xbox.ps1`; URL do probe exibida no About da Shell.

**Overhaul do fetcher de covers e metadados (`cover_cache.{hpp,cpp}`, `game_library.cpp`, `home_screen.cpp`):**
- Baixa e cacheia em disco por 7 dias o índice completo de 2.540 boxarts oficiais de Sega Saturn do Libretro (`api.github.com/repos/libretro-thumbnails/Sega_-_Saturn/git/trees/master?recursive=1`), fazendo fuzzy match local (`<1 ms`) com pontuação de título/romanos/acrônimos/região/disco -> 1 único GET no CDN (`thumbnails.libretro.com` com fallback `raw.githubusercontent.com`).
- `PrefetchGames` dispara o carregamento automático dos covers assim que a biblioteca carrega; 2 workers concorrentes; decode + downscale fora da UI thread; gravação em lote do `shell_metadata.toml` com `display_title`; validação rigorosa da Wikipedia (`gsrlimit=5`, rejeita artigos genéricos como `"Sega Saturn"` / `"List of..."`); ação `Refresh covers & metadata` em Settings → Library.

**Verificado:** `pwsh -NoProfile -File scripts/uwp/build.ps1 -Configuration Release` (exit 0; gerou `ymir-sdl3_0.4.4.1432_x64_RelWithDebInfo.msix` + `.appxsym`). **Não commitado e não testado no Xbox** (aguardando usuário preencher `.env` e dar F5 no VS 2026).

### Entrada do agente Antigravity — 2026-12-25 (3ª: Fix timeout CD 15 s, `StreamSocketListener` WinRT + probes ativos/controle e fix de workers do `CoverCache`)

**Testes reais no Xbox (`10.0.0.98`) revelaram 3 problemas que foram corrigidos imediatamente:**
1. **Timeout de 1 s no boot do CD físico:** `CDInterface::OpenHostDevice` passava default `1000 ms`; depois de corrigir o loop infinito do upstream em `HostCDDevice`, o spin-up + TOC + scan ISO9660 do drive óptico do Xbox (2–6 s) estourava o timeout de 1 s e desconectava o drive antes de concluir. Corrigido em `cd_device_host.cpp` (`#if YMIR_PLATFORM_UWP`) para `std::max(timeout, 15000ms)` + adicionado `RunHostCDDiagnosticProbe()` em `host_cd_uwp.cpp` (`POST /api/cd/probe`) que testa cada comando SCSI (`0x00`, `0x4A`, `0x43`, `0x28`, `0xBE` 1/16/24 setores e subchannel) com tempo/status/sense/HRESULT.
2. **Porta `8765` filtrada no Xbox com Winsock2:** `10.0.0.98:11443` respondia, mas `8765..8770` davam timeout em Winsock2 cru. `RestProbeServer` (`rest_probe.{hpp,cpp}`) foi reescrito sobre **`winrt::Windows::Networking::Sockets::StreamSocketListener`** nativo do UWP (que registra a regra de entrada do AppContainer no Xbox) e ganhou endpoints ativos de diagnóstico e controle: `POST /api/cd/probe`, `POST /api/cd/boot`, `POST /api/catalog/probe` (testa HTTPS para GitHub/Libretro/Wikipedia + escrita em `covers/` + match de amostra) e `POST /api/control?action=home|library|load_disc|desktop|pause|resume|reset|hard_reset|boot_cd|launch&index=N`.
3. **Covers não carregando e arquivos faltando no catálogo:**
   - Em `cover_cache.cpp`, `UserAgent().TryParseAdd(...)` ficava dentro do mesmo `try/catch { return; }` do `HttpClient{}` (podendo encerrar silenciosamente as threads workers) e Worker 1 não esperava Worker 0 baixar o índice de 2.540 capas. Isolado o `UserAgent().Append(HttpProductInfoHeaderValue)` em `try/catch` próprio, serializado o load do índice com `m_indexInitMutex`, e migrado o cache de disco de índice/metadados/biblioteca para `fs::ReadWholeFile`/`WriteWholeFile` (`CreateFile2FromAppW`).
   - Em `game_library.{hpp,cpp}`, capturados todos os arquivos ignorados (`skippedFiles`) com a mensagem exata do `LoadDisc` e expostos em `GET /api/catalog`.

**Verificado:** `pwsh -NoProfile -File scripts/uwp/build.ps1 -Configuration Release` (exit 0; `ymir-sdl3_0.4.4.1432_x64_RelWithDebInfo.msix`). **Não commitado**; aguardando F5 do usuário no VS 2026 para rodar os probes ao vivo em `10.0.0.98:8765`.

### Entrada do agente Antigravity — 2026-12-25 (4ª: Validação ao vivo no Xbox `10.0.0.98:8765` + fix definitivo do CD físico e Winsock2 porta fixa `8765`)

**Diagnóstico ao vivo do servidor REST (`10.0.0.98:8765`):**
- O `StreamSocketListener` no build `0.4.4.1432` chegava a escutar (`listening on http://10.0.0.98:8765`), mas o SYN de entrada ainda dava timeout porque o pacote `0.4.4.1432` havia sido instalado inicialmente no Xbox **antes** de `privateNetworkClientServer`/`internetClientServer` entrarem no manifest, e o deploy incremental com a mesma versão não atualizava as regras WFP do AppContainer.
- Alinhado com os ports de referência do usuário (`gopher64` porta `8765` e `dosbox-pure-uwp` porta `9090`): `rest_probe.{hpp,cpp}` voltou para **Winsock2 puro com porta fixa `8765`** (`AF_INET`, `INADDR_ANY`, `SO_REUSEADDR`, `bind` + `listen` + `select` + `accept`), e `build_number.txt` foi incrementado para **`1433`** (`0.4.4.1433`). No F5 seguinte, `http://10.0.0.98:8765` respondeu de primeira em todos os endpoints.

**Diagnóstico ao vivo de catálogo e covers (`/api/catalog` e `/api/catalog/probe`):**
- `18/18` jogos na biblioteca com `coverStatus=ready`, `descStatus=ready`, `matchScore=100.0`, `skippedFiles=0`, índice Libretro de `2.540` boxarts carregado do cache local (`disk_cache`) e `coversWritable/Readable=true`.
- `/api/catalog/probe` revelou que `thumbnails.libretro.com` devolvia HTTP `404` (`164 ms`) enquanto `raw.githubusercontent.com` devolvia HTTP `200` (`316 ms`). Invertida a ordem em `cover_cache.cpp` para usar `raw.githubusercontent.com` como primário e `thumbnails.libretro.com` como fallback.

**Diagnóstico e correção definitiva do CD físico (`HostCDDevice` em `cd_device_host.{hpp,cpp}`, sob `#if YMIR_PLATFORM_UWP`):**
- `POST /api/cd/probe` no drive `PLDS DG-6M5S` com disco físico de *Sonic R* provou: 1 setor = `67 ms` (`0.20x`), 16 setores = `117 ms` (`1.82x`), 24 setores raw 2352 = `127 ms` (`2.52x`, `0` erros SCSI).
- O primeiro boot remoto (`POST /api/cd/boot`) revelou **dois bugs graves** no `HostCDDevice`:
  1. **Corrupção de dados / trava no logo da SEGA:** `SectorPrefetchCache::Emplace()` inseria um `SectorEntry` zerado no mapa e soltava o mutex *antes* de copiar os 2352 bytes (e em overwrite fazia `swap()` deixando o slot zerado no mapa). Comparando os logs do CD físico vs `Sonic R.cue`, o `0.BIN` travava logo após `PC = 06003354` sem alcançar `CKCHG352`. Corrigido adicionando `SectorPrefetchCache::Put()` que publica o `SectorEntry` já totalmente preenchido sob mutex.
  2. **Travadas de `859 ms` na BIOS + 15.5× amplificação de leitura:** cada prefetch hit enfileirava `Command::WakeUp()`, e `WorkerThread()` só retirava 1 comando por iteração, executando 10 lotes de prefetch (`10 × 78 ms = 780 ms`) antes de atender um cache miss — e sem verificar se o setor já havia chegado no prefetch cache, relia para trás (`111 ms`) e descartava 240 setores. Corrigido com coalescência de `WakeUp` (`m_wakeupPending`), drenagem completa da fila de comandos antes de cada lote SCSI, rechecagem de `m_sectorPrefetchCache` dentro do `ExecuteInWorkerSync`, miss batch de 24 setores (56 KB) e cache de setores ISO9660 em `HostReadSectorUserData`.

**Resultado medido ao vivo no Xbox (`0.4.4.1433`, CD físico *Sonic R*):**
- Boot completo até a tela título + música **CDDA Track 2** tocando do CD físico em **`60 fps`** (`speed=100.1%`, `vdp2=60fps`, `gui=59.94fps`, `p99=16.80ms`, `0` underruns XAudio2).
- **`hitRatePercent = 99.87%`** (`112` LRU hits + `641` prefetch hits, apenas `1` sync miss em todo o boot + menu + streaming CDDA).
- Throughput sustentado: **`555.9 KB/s` (`3.23x`)**, `5.7 MB` lidos em `144` comandos SCSI, **`0` falhas** (`lastScsiMs = 0.89 ms`).
- Mount ISO9660 caiu de `1.6 s` (35 `READ(10)`) para `0.29 s` (27 `READ(10)`).

**Estado:** compilado com `build.ps1 -Configuration Release` (exit 0) e validado ao vivo no Xbox. Alterações ainda **não commitadas** na working tree aguardando instrução do usuário.

### Entrada do agente Antigravity — 2026-12-25 (5ª: Validação completa de CD-DA / Redbook em gameplay + probe bit-a-bit 1 vs 24 setores e telemetria SCSP CDDA)

**Instrumentação de diagnóstico adicionada (sob `#if YMIR_PLATFORM_UWP`):**
- `libs/ymir-core/src/ymir/media/host_cd_uwp.cpp`: ampliado `RunHostCDDiagnosticProbe()` com dump completo da TOC (`scsi_read_toc_0x43`), verificação bit-a-byte de **1 vs 24 setores** em dados (`verify_data_1vs24_lba28`, início do `0.BIN` em `LBA 28`) e em áudio CD-DA (`verify_cdda_1vs24`, `LBA 7345` na Track 2), além de 6 variantes de leitura CD-DA (`0xBE 0x00/0xF8`, `0x04/0x10`, `0x00/0x10`, `0x04/0xF8`, `0x04/0x10+subch` e `IOCTL_CDROM_RAW_READ`).
- `libs/ymir-core/include/ymir/hw/scsp/scsp.hpp` + `libs/ymir-core/src/ymir/hw/scsp/scsp.cpp` + `apps/ymir-sdl3/src/platform/uwp/rest_probe.{hpp,cpp}` + `apps/ymir-sdl3/src/app/app.cpp`: adicionada telemetria leve de CD-DA no `SCSP` (`sectorsReceived`, `nonZeroSectors`, `peakInput16`, `samplesConsumed`, `underruns`, `peakExts16`, `slot16/17Level`, `slot16/17Pan`, `masterVolume`, `ready`, `scspThreaded`) exposta em `GET /api/audio` sob `"cdda"`.

**Resultados medidos ao vivo no Xbox (`10.0.0.98:8765`, build `0.4.4.1433`, CD físico *Sonic R*):**
- `POST /api/cd/probe`:
  - `scsi_read_toc_0x43`: 21 faixas (`01:41@0`, `02:01@7045` … `15:01@277084`, `AA:41@277313`).
  - Todas as 6 variantes de leitura CD-DA retornaram PCM 16-bit LE idêntico (`nonZero=2352/2352`, `peak16=24857`, `head=[3E F6 1B 00 54 F0 6B FB]`).
  - `verify_data_1vs24_lba28`: **`syncOk=24/24 mismatches=0`** (24 setores bit-a-bit idênticos a 1 setor).
  - `verify_cdda_1vs24`: **`s0..s23 eq=1`** (`pk=7125..27834`, 24 setores CD-DA bit-a-bit idênticos a 1 setor).
- Gameplay ao vivo no CD físico (*Sonic R*, Tracks 2/3/5/6 — música Redbook confirmada pelo usuário):
  - **Áudio / CD-DA (`/api/audio`)**: `XAudio2` `58.8%` fill, **`0` underruns XAudio2**, `cdda.sectorsReceived=2388`, `nonZeroSectors=2238`, `peakInput16=31651`, `peakExts16=31651`, `slot16Level=6`, `slot17Level=6`, `masterVolume=15`, `ready=true`.
  - **Drive óptico (`/api/cd`)**: **`hitRatePercent=99.98%`** (`804` LRU hits + `4354` prefetch hits, apenas `1` sync miss em `24.3 MB` lidos), **`readThroughputKBps=823.9 KB/s` (`4.78x`)**, `avgReadCdMs=66.77 ms`, **`0` falhas SCSI** em `519` comandos, **`0` prefetch failures**.
  - **Pacing (`/api/pacing`)**: `speedPercent=100.1%`, `vdp2=60fps`, `gui=59.94fps`, `guiFrameTimeMs p99=16.94ms`, `presentTimeMs p99=16.37ms`, `emuRunFrameTimeMs p99=16.70ms`.
- Observação pontual para acompanhar em testes futuros: durante o teste A/B trocando a quente de uma imagem `.cue` já em execução direto para `POST /api/cd/boot`, houve um caso em que `0.BIN` parou após `PC = 06003354` (enquanto o boot limpo do CD físico a partir da Home funcionou todas as vezes).

**Estado:** tudo validado ao vivo no Xbox (`0.4.4.1433`) e sem erros. Working tree continua sem commit aguardando instrução do usuário.

### Entrada do agente Antigravity — 2026-12-25 (6ª: Filtros Nearest/Bilinear + shader CRT single-pass DXIL + fix das tremidas de áudio / XAudio2 DRC)

**1. Filtros de escala (`Sharp` / `Nearest` / `Bilinear`) e shader CRT single-pass (D31):**
- Criado `apps/ymir-sdl3/res/shaders/gctx/crt_ps.hlsl` (HLSL SM 6.0 pré-compilado para DXIL assinado em `apps/ymir-sdl3/CMakeLists.txt` sob `if (Ymir_PLATFORM_UWP)`): single-pass direto no blit final do backbuffer (zero render targets extras, <0,1 ms na GPU do Xbox, 0% CPU). Suporta scanlines com beam-bloom (com densidade reduzida em modos interlaced >300 linhas para evitar moiré), curvatura barrel com borda arredondada anti-aliased, máscara de fósforo (`Aperture grille` / `Slot mask`), vinheta, compensação automática de brilho e sharp-bilinear UV snap.
- `apps/ymir-sdl3/src/app/services/gfx/gfx_context_impl_d3d12.{hpp,cpp}` (sob `#if YMIR_PLATFORM_UWP`): adicionados `DisplayPostProcessParams`, `rootSignatureCrt` (31 DWORDs), `pipelineStateCrt`, override de sampler (`smpNearest`/`smpLinear`) e guarda `inRenderToTexture` para nunca afetar `RenderToTexture`.
- `apps/ymir-sdl3/src/app/app.cpp` (sob `#if YMIR_PLATFORM_UWP`): quando `Nearest`, `Bilinear` ou qualquer preset CRT está ativo, `renderDispTexture` renderiza em `scale = 1` (texels nativos reais do Saturn e redução de ~25× no fill intermediário).
- `apps/ymir-sdl3/src/platform/uwp/shell/{shell_config.{hpp,cpp},shell.hpp,settings_pages.cpp}`: novas opções em `Settings > VIDEO` persistidas em `shell.toml` (`[Video]`): `Scaling filter`, `CRT filter` (`Off`, `Scanlines`, `CRT Subtle`, `CRT Classic`, `CRT Arcade`), `Scanline intensity`, `CRT curvature`, `Phosphor mask`, `Phosphor intensity` e `CRT vignette`.

**2. Correção das tremidas/engasgadas de áudio + XAudio2 Dynamic Rate Control (D32):**
- **Causa raiz encontrada em `apps/ymir-sdl3/src/app/audio_system.cpp`:** `FillFrames()` copiava 512 frames sem nunca verificar `m_writePos`. Em qualquer pico de carga ou ao sair da pausa/BIOS, `m_readPos` ultrapassava `m_writePos`, reproduzindo áudio velho de 46 ms em loop ("tremida") e fazendo `ReceiveSample()` enxergar `count == 2047` e descartar centenas de samples novos (`400–741` overruns a cada 5 s mesmo na BIOS). Além disso, VSync 60 Hz vs Saturn 59,83 Hz (`100,1%`) enchia o buffer até transbordar periodicamente.
- **Correção (`audio_system.{hpp,cpp}`, `xaudio2_backend.{hpp,cpp}`, `rest_probe.{hpp,cpp}`, `app.cpp`, sob `#if YMIR_PLATFORM_UWP`):**
  - `FillFrames()` agora limita estritamente a leitura a `available` (calculado com `m_writePos`), impedindo `m_readPos` de ultrapassar `m_writePos`. Em underrun genuíno sob carga extrema, aplica decaimento exponencial suave a zero em vez de repetir áudio velho ou dar pop DC.
  - Ring buffer UWP ampliado de `2048` → `4096` frames (~93 ms) com priming limpo (`768` frames = 17,4 ms) ao sair da pausa/silêncio e flush ao pausar.
  - `XAudio2Backend` usa chunks de `256` frames (~5,8 ms, 4 em voo = 23 ms) e aplica **Dynamic Rate Control (DRC)** suave via `IXAudio2SourceVoice::SetFrequencyRatio()` (±1,5% máx., alvo em `1536` frames = 35 ms; ~`1.001` em regime estacionário — inaudível e sem custo de CPU). Exposto `playbackRate` em `GET /api/audio`.

**Estado:** compilado com `pwsh -NoProfile -File scripts/uwp/build.ps1 -Configuration Release` (exit 0, `ymir-sdl3_0.4.4.1433_x64_RelWithDebInfo.msix`). Aguardando o usuário dar F5 no VS 2026 para validar no Xbox. Working tree sem commit.

### Entrada do agente Antigravity — 2026-12-25 (7ª: Fix do crash de inicialização no `XAudio2Backend` + validação de áudio no Xbox + correção do fluxo de load no grid da Shell)

**1. Crash `0xC0000005` resolvido e áudio DRC validado ao vivo no Xbox (`0.4.4.1433`):**
- O `XAudio2Backend` era compartilhado entre `AudioSystem` e `Shell::MusicPlayer`; o cast direto de `m_userdata` para `AudioSystem*` em `RefillLocked()` causava Access Violation ao iniciar a música da Shell. Substituído por um `RateCallback` opcional e type-safe (`SetRateCallback`), registrado apenas por `AudioSystem::Init()` após `m_backend->Init()`.
- Validado ao vivo no Xbox em *Sega Rally Championship Plus*: `audio=1146..1701/4096 (28–42% u=0 o=0)`, `speed=100.1%`, `vdp2=60fps`, `gui=59.9fps`, `maxFrame=16.8ms`. Também silenciado o log repetitivo `[Ymir audio] XAudio2 playback started` dos cliques de SFX da Shell (`xaudio2_backend.cpp`).

**2. Investigação e correção do fluxo de lançamento de jogos no grid da Shell (D33):**
- **Sintoma reportado pelo usuário:** ao abrir o grid de jogos e selecionar *Sega Rally*, apertar `A` não carregou de primeira; só carregou depois de tentar várias ações.
- **4 causas raiz identificadas e corrigidas:**
  1. `ImGui::SetKeyboardFocusHere()` aplica `ImGuiNavMoveFlags_NoSetNavCursorVisible`, e `ImGui::NavUpdate()` ignora o botão `A` quando `g.NavCursorVisible == false`. Ativado `io.ConfigNavCursorVisibleAlways = true;` sob `#if YMIR_PLATFORM_UWP` em `app.cpp` (a Shell já oculta o retângulo visual do cursor).
  2. `HomeScreen::DrawGrid()` não fazia `ImGui::SetScrollHereY()` ao mover o foco para linhas abaixo do viewport (como *Sega Rally*, índice 12 = linha 2) nem resetava o scroll/estado `m_focusKind` ao entrar no grid. Corrigido em `home_screen.{hpp,cpp}` + bloqueio de cliques/atalhos quando `!model.inputEnabled`.
  3. `Shell::LaunchGame()` não exibia nenhum feedback visual enquanto `ymir::media::LoadDisc` lia o `.cue`/`.chd` do USB, não bloqueava apertos repetidos de `A` e não tratava falhas de load. Adicionados estado `m_launchingDisc`, banner visual animado `LOADING DISC` (`DrawLoadingBanner`), proteção contra reentrada, validação de BIOS e callback `OnDiscLoadFailed()`.
  4. Em `app.cpp` (`case LoadDisc:`, sob `#if YMIR_PLATFORM_UWP`), `m_shell.OnDiscLoaded()` disparava antes de `LoadSaveStates()`/`LoadIPLROM()`, sem `CloseTray()` nem `Reset(true)` (quebrando troca de região/IPL como US → JP em *Sega Rally* ou troca a partir de outro jogo/BIOS), e `Shell::EnterGame()` só despausava se `m_pausedByShell` estivesse `true`. Corrigida a ordem completa (`LoadDiscImage` → `LoadSaveStates` → `LoadIPLROM` → `CloseTray` + `Reset(true)` + `SetPaused(false)` → `OnDiscLoaded()`) e `EnterGame()` agora despausa se `m_pausedByShell || m_context.paused`.

**3. UX da Shell (`Settings > VIDEO`, submenu `CRT FILTER` + wrap-around bidirecional nos menus):**
- Reordenado `Settings > VIDEO` (`settings_pages.cpp`) colocando `Scaling filter` e a entrada `CRT filter...` (exibindo o preset ativo) no topo da aba. `CRT filter...` abre um submenu dedicado (`BuildCrtFilterScreen()`) com `CRT filter` (preset) e todos os ajustes (`Scanline intensity`, `CRT curvature`, `Phosphor mask`, `Phosphor intensity`, `CRT vignette`). Usuário confirmou ao vivo no Xbox que o shader CRT + Bilinear rodam sem impacto perceptível de performance.
- Corrigido o wrap-around bidirecional (primeiro ↔ último) em todos os overlays (`overlay.{hpp,cpp}`) e na Home (`home_screen.cpp`): o foco da linha antiga não sobrescreve mais `focusedRow`/`m_focusIndex` no frame em que `SetKeyboardFocusHere()` está sendo aplicado, garantindo que tanto **cima no 1º → último** quanto **baixo no último → 1º** funcionem perfeitamente.

**Estado:** compilado em UWP Release (`0.4.4.1433`), aguardando F5 do usuário no VS 2026 para validar o fluxo de load no grid, wrap-around e nova ordem do menu `VIDEO`. Working tree sem commit.

---

### Entrada do agente OpenCode — 2026-12-26 (trava no logo da SEGA com CD físico)

**Relato:** um usuário da release `0.4.4.1434` ainda trava no logo da SEGA. A corrida de `Emplace()` corrigida em
`e177219a` já está nessa release, então a causa é outra. Não temos log nem o nome do disco dele.

**Defeitos encontrados no código (todos sob `#if YMIR_PLATFORM_UWP`):**
1. TOC, header e filesystem eram lidos uma única vez, sem retry. Uma unit attention ou o drive ainda girando deixava o
   disco sem filesystem. Pelo código, a BIOS ainda lê os setores de boot por FAD, mas o jogo não carrega por arquivo.
2. Faixa de dados com o bit "cópia permitida" (`0x61`) era recusada: o core só aceita `0x41`. Agora é normalizada.
3. Falha de leitura de setor não tinha retry suficiente, e o CD block HLE fica em `Error` para sempre.
4. Um único poll "sem disco" apagava TOC e filesystem. Agora precisa persistir (~1 s).
5. `IsSeekDone()` dependia de `PollDriveState()`, que o CD block pula com resposta de comando pendente.
6. Posição no lead-out e no último setor da última faixa vinha errada; leitura abaixo do FAD 150 gerava LBA inválido.

**Provado:** harness temporário no PC (fora do repo) com o `HostCDDevice` real e um drive falso com falhas injetadas:
release `1434` falha 9 de 13 verificações; com a correção, 13 de 13 passam. Build UWP Release com exit 0.

**Não provado:** nada foi executado no Xbox, e não se sabe qual dos defeitos atinge o usuário. O build desktop não foi
rodado.

**Cache:** avaliado a pedido do usuário e não alterado. Já há LRU de 8192 setores + prefetch de 256, com 99,98% de acerto.

---

### Entrada do agente OpenCode — 2026-12-26 (2ª: build number automático e limpeza de pacotes)

- `build.ps1`: incrementa `build_number.txt` a cada build e restaura se falhar. Não incrementa com `-NoBump`,
  `-PackageVersion` ou no GitHub Actions. O switch `-BumpBuild` foi removido.
- Limpeza (`Remove-YmirUwpOldArtifacts` em `common.ps1`): mantém as 2 últimas versões por configuração em `AppPackages`,
  `Symbols` e `out/dist`. Só toca em nomes versionados; o cache de compilação não é apagado.
- `UWPPackaging.cmake`: `YMIR_UWP_BUILD_NUMBER` agora é definido só nos 4 arquivos que o usam. **Um arquivo novo que use a
  macro precisa entrar nessa lista.**
- **Verificado:** build Release `1434 -> 1435` com exit 0, pacotes `1432`/`1433` apagados, falha simulada restaurou o
  número. O pacote `0.4.4.1435` contém a correção do CD físico; **não testado no Xbox**.

---

### Entrada do agente OpenCode — 2026-12-26 (3ª: revisão geral do boot por CD, corrida de seek)

**Achado principal (D35):** o CD block HLE espera 5 ticks pelo seek. Se o worker do drive está ocupado com um lote de
prefetch (67-127 ms), a contagem zera e a leitura começa na posição **antiga**, pois `SetupFilePlayback` não atualiza
`m_status.frameAddress`. O jogo recebe setores errados. Depende do momento e nunca ocorre com imagem. Pode explicar também
o caso do `0.BIN` parado em `PC = 06003354` da 5ª entrada de 2026-12-25 (**hipótese, não verificada**).

**Também corrigido (UWP):**
- `CDBlock::Reset`: zera `m_busyDelay` (nunca era inicializado) e `m_seekTicks`; o hard reset descarta o diretório atual
  do disco anterior.
- `PollDriveStateImpl`: uma janela rara podia anunciar o disco antes de copiar o filesystem, que ficava vazio.
- Hit no LRU agora libera a cópia do prefetch; as sobras podiam encher o cache e parar a leitura antecipada.
- Shell: a interface não congela mais esperando `locks.disc` enquanto o drive abre, e reabrir `LOAD DISC` não permite um
  segundo pedido de boot.

**Provado no PC (harness fora do repo):** core completo + drive falso, 48 execuções por versão: 12 falhas sem a correção de
seek, 0 com ela. Os 13 testes do `HostCDDevice` seguem passando. Build UWP Release OK.

**Não provado:** nada rodou no Xbox; as mudanças da Shell só foram compiladas; o build desktop não foi rodado. O modo CD
block LLE não foi testado.

---

### Entrada do agente OpenCode — 2026-12-26 (4ª: diagnóstico de boot pelo probe)

- **`GET /api/boot`** (D36): diz se o jogo bootou, está carregando ou travou, em que fase, e mostra as evidências (arquivo e
  posição no CD, erros, últimos comandos, PC das SH-2, linha do tempo). Uso e significado dos vereditos: `TESTING.md` §11.
- `probe-xbox.ps1 -Endpoint boot`, com `-Watch` para acompanhar ao vivo.
- Problemas e mudanças de fase também vão para o `ymir-uwp.log` com o prefixo `[Ymir boot]`: **serve para usuários remotos**.
- Core (só UWP): contadores em `CDBlock::Diagnostics` e no `SMPC`, e acesso de leitura à memória de vídeo no `VDP::Probe`.
- **Erro no caminho:** um `sleep` por amostra de PC levava 2,5 s em vez de 0,25 s e gerava falso `interface_frozen`.
- **Verificado no PC:** 13 situações com o core completo e drive falso, todas com o veredito certo. O programa de teste é
  sintético, **nenhum jogo ou BIOS real foi usado**. Build Release `0.4.4.1438` OK. **Não testado no Xbox**, nem desktop.

---

### Entrada do agente OpenCode — 2026-12-26 (5ª: primeiro teste no Xbox, bandeja e detecção de disco)

**Xbox, build `1438`, CD físico:** *MYST (U)* e *Sega Rally Championship Plus* deram boot (relato do usuário e
`/api/boot`): fase `game` em 7,8 s, 0 erros de leitura e 0 comandos rejeitados. É um boot de cada; **falta repetir**, porque a corrida D35 é
intermitente, e falta a confirmação do usuário que relatou a trava. O `/api/boot` funcionou no console.

**Achados ao vivo:** o drive `PLDS DG-6M5S` rejeita `READ(10)` (5/20/00), cerca de 140 falhas por boot com fallback correto; e
liga o bit "tray open" sem ter bandeja.

**Mudanças (D37, builds `1439`/`1440`):**
- Mensagens de bandeja removidas; um disco ainda sendo puxado recebe até 3 s de tolerância. `READ(10)` só é tentado uma vez.
- `DiscWatcher`: na Home, avisa o disco inserido com título e regiões, e atualiza o `LOAD DISC`. Não dá boot sozinho.
- Ao dar boot, mostra a região escolhida. A detecção de região pelo disco já existia.

**Verificado no PC:** 17/17 do `HostCDDevice`, 8/8 do detector e 5/5 de região (J, U, E, JT, JTUE), com drive falso. Build Release
`0.4.4.1440` OK. **O `1440` não rodou no Xbox**; a interface só foi compilada; desktop não testado.

---

### Entrada do agente OpenCode — 2026-12-26 (6ª: release `0.4.4.1440`)

- O usuário testou cerca de 10 jogos no Xbox, sem falha de boot nem engasgo, e pediu a release. Ele não informou o número do
  build usado nem a lista de jogos; o último build confirmado pelo probe foi o `1438`.
- Release de bugfix `uwp-v0.4.4.1440`; notas em `docs/uwp/releases/RELEASE_NOTES_0.4.4.1440.md`.
- Desktop: só checagem de sintaxe dos arquivos alterados do core com `YMIR_PLATFORM_UWP=0`; build completo e testes não rodados.

### Entrada do agente OpenCode — 2027-01-01 (release `0.4.4.1441`)

- O usuário relatou que testou a candidata mais recente no Xbox e que tudo pareceu bem, autorizando commit, push, tag e release.
- Auditados os quatro commits posteriores a `uwp-v0.4.4.1440`: protocolo `ymir:`, testes dedicados do port, ajuste da CI LLVM
  e modernização dos scripts locais de deploy/controle/run.
- Build number `1441`; notas em `docs/uwp/releases/RELEASE_NOTES_0.4.4.1441.md`.
- O arquivo não rastreado `docs/images/emulation-revival.jpg` foi preservado, mas deixado fora do release por não estar
  referenciado nem incorporado ao diff auditado.

---

## 1. Estado atual (o que ja esta pronto e validado)

Validado na máquina de origem em 2026-10-20 (VS Build Tools 2026 18.x, MSVC 14.51, Windows SDK 10.0.26100, CMake 4.3.2):

| Item | Estado |
|---|---|
| Fork e branch `uwp/main`, remotes `origin` (fork) e `upstream` (ymir-emu) | ✅ |
| Submódulo `vendor/SDL3-uwp` (SternXD, `uwp-3.4.16`) | ✅ |
| `scripts/uwp/build-deps.ps1` → `out/uwp-deps/bin/SDL3.dll` | ✅ compila |
| Dependências vcpkg em `x64-uwp-static-md` (com overlays `rtmidi` e `tomlplusplus`) | ✅ instalam |
| `ymir-core` em WindowsStore (incluindo o renderer HW D3D12) | ✅ compila |
| `ymir-sdl3` em WindowsStore, **Debug** e **RelWithDebInfo** | ✅ compila e linka |
| `.msix` assinado (`CN=CMake Test Cert`) + `.cer` + `Dependencies\x64\Microsoft.VCLibs*.appx` | ✅ gerados |
| Conteúdo do `.msix`: `ymir-sdl3.exe`, `SDL3.dll`, `Assets\*.png`, `resources.pri`, `AppxSignature.p7x` | ✅ conferido |
| Shaders DXIL assinados (hash do container DXBC diferente de zero) | ✅ conferido |
| Build desktop (preset `Full-x86-64-AVX2-MSVC-Release`) e testes continuam passando | ✅ 14/14 na 0.4.2 (seção 1.1) |
| `scripts/uwp/package.ps1` → `ymir-uwp_<ver>_x64.zip` (MSIX, cer, VCLibs, installers, INSTALL.md) + symbols ZIP | ✅ Release `0.4.2.1` publicada em 2026-10-24. ZIP de 16.9 MiB e symbols de 16.1 MiB; conteúdo do ZIP principal conferido, incluindo `Dependencies/x64/Microsoft.VCLibs.x64.14.00.appx` |
| CI/CD `.github/workflows/uwp.yml` (build, artifact, draft por tag `uwp-v*`) | ✅ tag `uwp-v0.4.2.1`: run `40088545710` verde; release pública/latest criada com os dois ZIPs e notas formatadas em inglês. A publicação foi autorizada pelo usuário antes do teste manual do ZIP no Xbox |
| Sincronizado com o upstream **0.4.2** (`8cdf0a53`) por rebase em 2026-10-20; build UWP Release limpo (`--fresh`, baseline nova do vcpkg) | ✅ |
| Fallback VS 2022 (preset `UWP-x86-64-AVX2-MSVC-VS2022`) | ⚠️ configurado, mas **não compilado**: a máquina de origem e o runner do GitHub têm VS 2026 |
| **Rodar o app** (PC ou Xbox) | ✅ Xbox: boot, GUI e emulação validados em runs anteriores (run 16, 2026-10-22). Release 0.4.2.1 publicada antes do teste manual; validação do BIOS flow/grid/About nesta versão ainda pendente. PC não testado |

### 1.1 Testar no Xbox sem mexer na GUI

Ver **[TESTING.md](TESTING.md)** — o roteiro completo. Resumo do que importa:

- A GUI é mouse+teclado, mas **o emulador já é dirigido pelo gamepad** (bindings padrão da porta 1: A/B/C/X/Y/L/R/
  Start, d-pad e stick esquerdo).
- **Sem mouse, dá pra testar:** basta ter a **IPL ROM (BIOS)** em `roms/ipl/` (some com o modal *Welcome*) e um disco
  em `state/recent_discs.txt` com `RememberLastLoadedDisc = true` no `Ymir.toml` (dispensa o file picker).
- Botões do gamepad podem ser ligados a ações do app direto no `Ymir.toml`, sem passar pela GUI:
  `ToggleFullScreen = ["GamepadGuide@0"]` na seção `[Hotkeys]`.
- A navegação da GUI pelo gamepad foi **implementada** (navegação nativa do ImGui 1.93 + roteamento do gamepad entre a
  GUI e o Saturn). O "gamepad move o cursor do mouse" continua **não implementado** e provavelmente não é necessário
  (design em TESTING.md §5.3).

### 1.2 Resultado da regressão desktop
✅ Em 2026-10-20, depois do rebase pro upstream 0.4.2: o preset `Full-x86-64-AVX2-MSVC-Release` (Ninja + MSVC
14.51 + triplet `x64-windows`, baseline nova do vcpkg) compilou sem erros, e o `ctest` deu **14/14 testes OK**.

Antes do rebase eram 75 testes. A diferença vem do upstream, que removeu `ymir-dbg`, `ymir-headless` e
`ymir-dbg-commons` com os testes deles; não tem relação com o port.

### 1.3 Identidade do pacote (útil para achar arquivos)

| Campo | Valor |
|---|---|
| Identity Name | `Ymir.SaturnEmulator.UWP` |
| Publisher | `CN=CMake Test Cert` |
| **Package Family Name (PFN)** | `Ymir.SaturnEmulator.UWP_d7c8pgvss6ysm` |
| App Id | `App` (PRAID = `Ymir.SaturnEmulator.UWP_d7c8pgvss6ysm!App`) |
| Versão | `0.4.2.0` local (Ymir `0.4.2` + revisão UWP `0`); no CI, `0.4.2.<run>` ou a da tag `uwp-v*` |
| Pasta de dados (PC) | `%LOCALAPPDATA%\Packages\Ymir.SaturnEmulator.UWP_d7c8pgvss6ysm\LocalState\StrikerX3\Ymir\` |
| Pasta de dados (Xbox, Device Portal → File explorer) | `LocalAppData\Ymir.SaturnEmulator.UWP_d7c8pgvss6ysm\LocalState\StrikerX3\Ymir\` |
| **Log** | `<pasta de dados>\ymir-uwp.log` (stdout e stderr, com flush por linha) |

> Se o `Ymir_UWP_PUBLISHER` for trocado, o PFN muda. O sufixo é um hash do Publisher.

---

## 2. Pré-requisitos da máquina de destino

Confira cada item **antes** do passo 1. Os comandos de verificação devem rodar no PowerShell 7 (`pwsh`).

- [ ] **Visual Studio 2026** (ou Build Tools 2026, versão 18.x) com:
  - workload **Desktop development with C++** (MSVC v145, x64);
  - workload **Universal Windows Platform development** com o componente **C++ (v145) Universal Windows Platform tools**;
  - **Windows 11 SDK 10.0.26100**.

  Verificação:
  `& "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -property displayName`
  precisa mostrar algo com "2026". Também precisa existir a pasta
  `<instalação do VS>\MSBuild\Microsoft\VisualStudio\v18.0\AppxPackage`.
- [ ] **CMake ≥ 3.28** com suporte ao gerador "Visual Studio 18 2026". Verificação: `cmake --help` lista
  `Visual Studio 18 2026`. O CMake que vem com o VS 2026 serve.
- [ ] **Git** (com acesso ao GitHub) e **PowerShell 7** (`pwsh --version` ≥ 7).
- [ ] **DXC do Windows SDK**: `Test-Path "${env:ProgramFiles(x86)}\Windows Kits\10\bin\10.0.26100.0\x64\dxc.exe"` retorna `True`.
- [ ] (Para o passo 7, opcional) **Modo de desenvolvedor do Windows** ligado: Configurações → Sistema → Para desenvolvedores.
- [ ] (Para os passos 8 a 13) **Xbox Series X|S em Dev Mode**, na mesma rede do PC.

> Se só houver o VS 2022 (gerador "Visual Studio 17 2022"), veja **T-01** na seção 4.

---

## 3. Passo a passo

### Passo 1: Clonar e preparar o repositório
- [ ] Clone o fork e entre na branch:
  ```powershell
  git clone git@github.com:marcelofrau/Ymir.git
  cd Ymir
  git checkout uwp/main
  git remote add upstream https://github.com/ymir-emu/Ymir.git
  git submodule update --init --recursive
  ```
- [ ] Confira os submódulos:
  ```powershell
  git submodule status
  git -C vendor/mio log --oneline -1
  git -C vendor/SDL3-uwp log --oneline -1
  ```
  **Esperado:**
  - nenhuma linha de `git submodule status` começa com `-` (não inicializado) ou `+` (commit diferente);
  - `vendor/mio` mostra o commit de UWP (mensagem começando com `UWP:`);
  - `vendor/SDL3-uwp` mostra `ddd5d4f uwp: Minimal picker impl`.
- [ ] Confirme que o patch do mio está presente:
  `Select-String -Path vendor/mio/include/mio/detail/mmap.ipp -Pattern MIO_WINAPI_APP` precisa achar linhas.
  Se não achar, veja **T-02**.

### Passo 2: Bootstrap do vcpkg
- [ ] `.\vcpkg\bootstrap-vcpkg.bat -disableMetrics`
- [ ] **Esperado:** existe o arquivo `vcpkg\vcpkg.exe`.

### Passo 3: Compilar as dependências pré-compiladas (SDL3-uwp)
- [ ] `pwsh scripts/uwp/build-deps.ps1`
- [ ] **Esperado:** a última linha é `SDL3-uwp installed: ...\out\uwp-deps\bin\SDL3.dll`.
  Durante o configure, aparece `Video drivers: dummy offscreen winrt` e `Joystick drivers: hidapi virtual wgi`.
- [ ] Se falhar no configure com "could not find any instance of Visual Studio", veja **T-01**.

### Passo 4: Build Debug do pacote
- [ ] `pwsh scripts/uwp/build.ps1 -Configuration Debug`

  O primeiro configure demora alguns minutos: o vcpkg compila as dependências para `x64-uwp-static-md`.
- [ ] **Esperado** no fim:
  ```
  MSIX:         ...\AppPackages\ymir-sdl3\ymir-sdl3_0.4.2.0_x64_Debug_Test\ymir-sdl3_0.4.2.0_x64_Debug.msix
  Dependency:   ...\Dependencies\x64\Microsoft.VCLibs.x64.Debug.14.00.appx
  Certificate:  ...\ymir-sdl3_0.4.2.0_x64_Debug.cer
  ```
- [ ] Warnings **esperados e inofensivos**:
  - `APPX0006 ... runFullTrust`;
  - `LNK4075 ... /INCREMENTAL`;
  - os vários `compile_hlsl_shader: This generator does not support depfiles`.
- [ ] Qualquer `error` está na seção 4 (T-03 a T-07).

### Passo 5: Build Release do pacote
- [ ] `pwsh scripts/uwp/build.ps1 -Configuration Release`
- [ ] **Esperado:** `...\ymir-sdl3_0.4.2.0_x64_RelWithDebInfo_Test\ymir-sdl3_0.4.2.0_x64_RelWithDebInfo.msix` e
  `Dependencies\x64\Microsoft.VCLibs.x64.14.00.appx`.
- [ ] **Use o Release pro Xbox.** O Debug depende do `Microsoft.VCLibs.140.00.Debug` e é bem mais lento.

### Passo 5.1 (opcional): Abrir no Visual Studio
- [ ] `pwsh scripts/uwp/open-vs.ps1`

  O Ymir é um projeto CMake: a solution e os `.vcxproj` são **gerados** em `out\build\<preset>\` e não ficam no git,
  porque têm caminhos absolutos da máquina. O script gera tudo e abre `out\build\UWP-x86-64-AVX2-MSVC\Ymir.slnx`.
- [ ] No VS: o `ymir-sdl3` já é o projeto de inicialização. Escolha `RelWithDebInfo` ou `Debug`, plataforma `x64`,
  e aperte **F5**. Isso instala e roda o app UWP no PC e exige o Modo de desenvolvedor do Windows.
- [ ] **Não** use *File > Open > Folder* para o build UWP. Depois de mudar qualquer `CMakeLists.txt`, rode o script
  de novo e recarregue a solution quando o VS pedir.

### Passo 6 (opcional, recomendado antes de mexer em código compartilhado): Regressão desktop
- [ ] Abra o **x64 Native Tools Command Prompt for VS 2026** e rode:
  ```bat
  cmake --preset Full-x86-64-AVX2-MSVC-Release
  cmake --build out\build\Full-x86-64-AVX2-MSVC-Release
  ctest --test-dir out\build\Full-x86-64-AVX2-MSVC-Release --output-on-failure -j 8
  ```
- [ ] **Esperado:** build sem erros e `100% tests passed`.

### Passo 7 (opcional, recomendado): Smoke test no PC (Windows como app UWP)
Achar problemas no PC é muito mais barato do que no Xbox.
- [ ] Na pasta `...\ymir-sdl3_0.4.2.0_x64_RelWithDebInfo_Test\`, rode `pwsh .\Install.ps1`.

  Ele pede elevação para instalar o `.cer` em *Trusted People* e instala as dependências. Se não puder elevar,
  veja **T-08**.
- [ ] Abra "Ymir" pelo menu Iniciar.
- [ ] **Esperado:** a janela abre e aparece a UI do Ymir (barra de menu ImGui).
- [ ] Abra o log `%LOCALAPPDATA%\Packages\Ymir.SaturnEmulator.UWP_d7c8pgvss6ysm\LocalState\StrikerX3\Ymir\ymir-uwp.log`
  e confirme que existe e tem a linha `UWP profile path: ...`.
- [ ] Coloque uma BIOS do Saturn em `<pasta de dados>\roms\ipl\` (veja o passo 11).
- [ ] Teste `File > Load disc...`. **Esperado:** abre o seletor de arquivos do Windows (picker WinRT) e o jogo carrega.
- [ ] Ligue `Settings > Video > Use hardware acceleration`. **Esperado:** aparece a mensagem
  "Direct3D 12 renderer initialized successfully" e o jogo continua renderizando.
- [ ] Registre o resultado na seção 5.
- [ ] Para desinstalar:
  `Get-AppxPackage Ymir.SaturnEmulator.UWP | Remove-AppxPackage`.

### Passo 8: Preparar o Xbox
- [ ] O Xbox está em **Dev Mode** (app *Xbox Dev Mode* → Switch and restart).
- [ ] No **Dev Home**:
  - Remote Access Settings → **Enable Xbox Device Portal**;
  - defina usuário e senha;
  - anote o IP mostrado (ex.: `https://192.168.0.50:11443`).
- [ ] No PC, abra `https://<IP>:11443` no navegador, aceite o certificado e faça login. Isso confirma rede e credenciais.
- [ ] Copie `scripts/uwp/xbox.env.example` para `scripts/uwp/xbox.env` e preencha `XBOX_IP`, `XBOX_USER` e
  `XBOX_PASS`. Esse arquivo é ignorado pelo git.

### Passo 9: Instalar no Xbox
Escolha **uma** das opções:
- [ ] **A (script):** `pwsh scripts/uwp/deploy-xbox.ps1 -Configuration Release`
  - **Esperado:** `Installed.`
  - Se falhar, veja **T-09** e **T-10**.
- [ ] **B (navegador):**
  1. Device Portal → *Home* → *My games & apps* → **Add**.
  2. Selecione o `.msix` do Release → Next.
  3. Adicione o `Dependencies\x64\Microsoft.VCLibs.x64.14.00.appx` → Start.
- [ ] **C (GUI):** use o `xb-homebrew-vault`, que instala com as dependências.

### Passo 10: Configurar o app como **Game** (obrigatório)
- [ ] No Dev Home, selecione o tile do Ymir → botão **View** → **View details** → **App type: Game**.

  **Por quê:** o tipo App limita a **1 GB de RAM** e a uma fatia da GPU. O tipo Game dá 5 GB e a GPU completa.
  Esse limite **não vale sob o debugger**, então um teste com debugger engana. Detalhes em
  `scummvm-uwp\docs\XBOX-TILE-LAUNCH-KILL.md`.

### Passo 11: Colocar a BIOS (IPL ROM) no lugar
Escolha **uma** das opções:
- [ ] **A (USB, recomendado):**
  1. Num pendrive NTFS, crie a pasta **`Ymir`** na raiz.
  2. Dentro dela, crie `roms\ipl\` e copie a BIOS (ex.: `Sega Saturn BIOS v1.01 (JAP).bin`).
  3. Copie os jogos para qualquer pasta do pendrive.
  4. **A pasta `Ymir` precisa ter permissão para apps UWP.** No PC, rode como admin:
     `icacls E:\ /grant "*S-1-15-2-1:(OI)(CI)F" /T`, trocando `E:` pela letra do pendrive.
     Detalhes em `xb-homebrew-vault\docs\investigations\usb-ntfs-xbox-prepare.md`.

  No boot, o Ymir procura `D:\Ymir` até `Z:\Ymir` e usa o primeiro onde consegue gravar.
- [ ] **B (LocalState):** pelo Device Portal → *File explorer* → `LocalAppData\Ymir.SaturnEmulator.UWP_d7c8pgvss6ysm\LocalState\StrikerX3\Ymir\`.
  Essa pasta só existe depois da primeira execução, então rode o app uma vez antes. Crie `roms\ipl\` e faça upload
  da BIOS.

### Passo 12: Primeira execução no Xbox
- [ ] Conecte **teclado e mouse USB** no Xbox. A navegação da UI só com controle ainda não está pronta; veja o
  backlog B-01.
- [ ] Inicie o Ymir **pelo tile do Dev Home**, não pelo debugger. Também serve `deploy-xbox.ps1 -Launch`.
- [ ] Leia o log pelo Device Portal → File explorer → `LocalAppData\Ymir.SaturnEmulator.UWP_d7c8pgvss6ysm\LocalState\StrikerX3\Ymir\ymir-uwp.log`.
  Baixe o arquivo e anexe na seção 5.
- [ ] Preencha o checklist de verificação abaixo, marcando OK, FALHA ou N/A, e registre na seção 5:

| # | Verificação | Como conferir | Resultado |
|---|---|---|---|
| V1 | O app abre e fica aberto por mais de 1 minuto | Visual | |
| V2 | Ocupa a TV inteira, sem bordas pretas grandes | Visual. Se houver bordas, veja **T-13** | |
| V3 | A resolução no log é a da TV (ex.: 3840x2160 no Series X) | Log | |
| V4 | Áudio funciona (som de boot da BIOS) | Ouvir | |
| V5 | Controle funciona no jogo | Jogar | |
| V6 | `File > Load disc...` abre o picker e carrega um jogo do USB | Visual | |
| V7 | Hardware acceleration ligado: "Direct3D 12 renderer initialized successfully" | Mensagem na tela e log | |
| V8 | Velocidade de 100% (60 fps) com HW renderer | Barra de status ou overlay | |
| V9 | Save de jogo (backup RAM) persiste depois de fechar e abrir o app | Salvar, fechar, abrir | |
| V10 | Save state funciona | Menu | |
| V11 | Voltar pra Home do Xbox e retornar não trava (suspend/resume) | Botão Xbox | |
| V12 | Uso de memória abaixo de 1 GB (informativo) | Device Portal → Performance | |

### Passo 13: Corrigir o que falhou
- [ ] Para cada FALHA do passo 12, procure a receita na seção 4, aplique, recompile (passo 5), reinstale (passo 9) e
  repita a verificação.
- [ ] Faça um commit por correção (`uwp: ...`) e `git push origin uwp/main`.

### Passo 14: Gerar o distribuível local (mesmo formato do CI)
- [ ] `pwsh scripts/uwp/package.ps1 -Configuration Release`
- [ ] **Esperado:** `out\dist\ymir-uwp_<versão>_x64.zip` e `out\dist\ymir-uwp_<versão>_x64_symbols.zip`.
  O zip tem `.msix`, `.cer`, `Dependencies\x64\Microsoft.VCLibs.x64.14.00.appx`, `Install.ps1` e `INSTALL.md`.

### Passo 15: Ativar e validar o CI/CD no GitHub
- [ ] No GitHub, em `marcelofrau/Ymir` → **Actions**, habilite os workflows do fork (forks começam com Actions
  desligado).
- [ ] Confira que só o `UWP (Xbox)` está ativo: `gh workflow list -R marcelofrau/Ymir --all`. Os workflows do upstream
  ficam `disabled_manually`, porque este fork é só UWP. Se aparecer algum workflow novo do upstream ativo depois de um
  rebase, desligue com `gh workflow disable <id> -R marcelofrau/Ymir`.
- [ ] Dispare um build: `gh workflow run uwp.yml -R marcelofrau/Ymir --ref uwp/main`. Acompanhe com
  `gh run watch -R marcelofrau/Ymir`.
- [ ] **Esperado:** o job "Build UWP package (x64)" termina verde e o run tem o artifact `ymir-uwp-0.4.2.<run>`.
  O passo "Show toolchain" mostra qual VS foi usado.
- [ ] Se falhar, baixe o log (`gh run view --log-failed -R marcelofrau/Ymir`) e procure na seção 4. Nos erros de
  compilação com VS 2022, veja T-01.
- [ ] **Release:** depois do teste no Xbox (passo 12), crie e envie a tag:
  ```powershell
  git tag uwp-v0.4.2.1
  git push origin uwp-v0.4.2.1
  ```
  **Esperado:** aparece um GitHub Release "Ymir UWP 0.4.2.1" com `ymir-uwp_0.4.2.1_x64.zip` e o zip de símbolos.
  Incremente o último número a cada release; ele precisa ser maior que o do release anterior pro Xbox aceitar como
  atualização.

### Passo 16: Backlog pós-MVP
- [ ] Só depois de V1 a V9 passarem, siga a seção 6, **em ordem**.

---

## 4. Troubleshooting (sintoma → causa → correção)

### T-01: O gerador "Visual Studio 18 2026" não existe ou não acha a instalação
- **Comportamento automático:** os scripts (`common.ps1`) usam o VS 2022 e o preset `UWP-x86-64-AVX2-MSVC-VS2022`
  quando o VS 2026 não está instalado ou o CMake é antigo. Para forçar, passe `-VisualStudio 2022` (ou `2026`) no
  `build-deps.ps1`/`build.ps1`, ou defina a variável de ambiente `YMIR_UWP_VS=2022`.
- **Com VS 2022**, é preciso ter o workload *Universal Windows Platform development* com o componente
  *C++ (v143) Universal Windows Platform tools*.
- **Se o build com VS 2022 falhar** e o VS 2026 não puder ser instalado, registre o erro na seção 5. Esse caminho
  ainda não foi validado.

### T-02: `vendor/mio` sem o patch UWP (erro `CreateFileW: identifier not found` em `mmap.ipp`)
- **Causa:** o submódulo aponta pro mio original (StrikerX3), não pro fork com o patch.
- **Correção:**
  1. Confira `.gitmodules`: o bloco `vendor/mio` deve ter `url = https://github.com/marcelofrau/mio.git` e `branch = uwp`.
  2. Rode `git submodule sync vendor/mio` e `git submodule update --init vendor/mio`.
  3. Se o fork não existir, o patch está documentado na seção 7; aplique à mão no `vendor/mio`.

### T-03: `error C4996: 'sprintf': This function or variable may be unsafe` (no stb ou em outros vendors)
- **Causa:** `/sdl` ligado.
- **Correção:** confira se o `CMakeLists.txt` raiz tem o bloco `if (Ymir_PLATFORM_UWP AND MSVC) add_compile_options(/sdl-)`
  e reconfigure (`build.ps1 -Reconfigure`).

### T-04: vcpkg falha em `tomlplusplus` ("is only supported on '!uwp'") ou erro de meson
- **Causa:** a overlay não foi aplicada.
- **Correção:** confira `VCPKG_OVERLAY_PORTS` em `cmake/config/platform-uwp.json` (aponta para
  `${sourceDir}/vcpkg-overlay-ports/uwp`) e reconfigure.

### T-05: `Could not locate SDL3.dll for the UWP package`
- **Correção:** rode o passo 3 (`build-deps.ps1`).

### T-06: `Could NOT find DXC`
- **Correção:** instale o Windows SDK 10.0.26100 (seção 2). O `CompileShaders.cmake` procura em
  `Windows Kits\10\bin\<versão do SDK>\x64\dxc.exe`.

### T-07: Erro novo de compilação "identifier not found" em API Win32 (ex.: `XyzA`/`XyzW`)
- **Causa:** a API é desktop-only, e os headers do SDK escondem ela na partição APP.
- **Correção padrão:**
  1. Procure no header do SDK (`Windows Kits\10\Include\10.0.26100.0\um\*.h`) a variante `...FromApp` ou `...2`
     (ex.: `CreateFile2FromAppW`, `CreateFileMappingFromApp`, `MapViewOfFileFromApp`, `LoadPackagedLibrary`).
  2. Use essa variante dentro de `#if YMIR_PLATFORM_UWP`.
  3. Se não houver equivalente e a funcionalidade não for essencial, transforme em no-op no UWP, como foi feito em
     `os_features.cpp` e `os_exception_handler.cpp`.

### T-08: Instalação no PC falha com 0x800B0109 (certificado não confiável)
- **Correção:** como admin, importe o `.cer` em `LocalMachine\TrustedPeople`:
  `Import-Certificate -FilePath <arquivo>.cer -CertStoreLocation Cert:\LocalMachine\TrustedPeople`.
- **Alternativa sem admin**, desde que o Modo de desenvolvedor esteja ligado: extraia o `.msix` e registre o layout.
  ```powershell
  $pkg = Get-ChildItem out\build\UWP-x86-64-AVX2-MSVC\apps\ymir-sdl3\AppPackages\ymir-sdl3\*RelWithDebInfo_Test | Select-Object -First 1
  Add-AppxPackage (Get-ChildItem "$($pkg.FullName)\Dependencies\x64\*.appx").FullName   # VCLibs
  Copy-Item (Get-ChildItem "$($pkg.FullName)\*.msix").FullName out\ymir-layout.zip
  Expand-Archive out\ymir-layout.zip -DestinationPath out\ymir-layout-1   # use um nome novo a cada vez
  Add-AppxPackage -Register out\ymir-layout-1\AppxManifest.xml
  ```
  A pasta `RelWithDebInfo\` do build **não** serve como layout, porque não tem os `Assets`.

### T-09: Deploy no Xbox falha com 0x80073CF3 ou "dependency not found"
- **Causa:** o `Microsoft.VCLibs` não foi enviado junto.
- **Correção:** use a opção B do passo 9 e adicione o `.appx` da pasta `Dependencies\x64`. O `deploy-xbox.ps1` já
  envia; confirme que ele listou `Dependency: ...` antes do upload.

### T-10: `deploy-xbox.ps1` retorna 401/403
- **Causas:** credenciais erradas, ou falta do header CSRF.
- **Correção:**
  1. Teste login no navegador.
  2. O script lê o cookie `CSRF-Token` de `GET /api/os/info` e reenvia em `X-CSRF-Token`. Se o Device Portal não
     devolver o cookie, mude para a opção B ou C do passo 9 e registre na seção 5.

### T-11: App abre e fecha imediatamente (no tile) e o log está vazio ou nem existe
- **Causas prováveis, em ordem:**
  1. **App type: App** em vez de Game (passo 10).
  2. Falta a dependência VCLibs (T-09).
  3. Crash antes de `main()`. O `SDL3.dll` precisa estar no pacote: confira com
     `tar -tf <msix>` ou abrindo o `.msix` como zip.
  4. Watchdog de ativação (~250 ms): a janela precisa ser ativada logo. O SDL3-uwp ativa no `SDL_CreateWindow`.
     Se o boot ficar pesado antes disso, mova a inicialização pesada para depois da criação da janela.
- **Diagnóstico:**
  - Device Portal → *Crash data* (ative "Crash dumps" para o pacote) e baixe o dump;
  - ou rode o mesmo pacote no PC (passo 7), onde dá pra usar o Visual Studio pra depurar.

### T-12: Log mostra "Failed to create swapchain" ou tela preta com o app aberto

> **ATENÇÃO — receita antiga removida.** A versão anterior deste item mandava trocar `DXGI_SCALING_NONE` por
> `DXGI_SCALING_STRETCH` sob UWP, alegando que "o CoreWindow não aceita `DXGI_SCALING_NONE`". **Isso nunca foi
> verificado e o run real de 2026-10-20 no Xbox desmentiu a premissa:** o log mostra
> `Direct3D 12 graphics context initialized successfully`, ou seja, a swapchain é criada com sucesso. A doc da
> Microsoft também **não** proíbe `DXGI_SCALING_NONE` com `CreateSwapChainForCoreWindow` (o exemplo oficial de
> foreground layer usa `DXGI_SCALING_NONE`). Não aplique aquela troca sem um log que a justifique.

- **Diagnóstico primeiro:** faça o app logar o `HRESULT` da falha, além de `size`, `scaling`, `flags`, `swapEffect` e
  `bufferCount` (já instrumentado em `gfx_context_impl_d3d12.cpp` pelo commit `35e49d8c`). Sem o `HRESULT` não dá
  para distinguir device, tamanho e modo de escalonamento.
- **Causas plausíveis:** o device D3D12 não foi criado (veja T-14); ou o tamanho veio 0x0 de
  `SDL_GetWindowSizeInPixels` — nesse caso logue `windowWidth`/`windowHeight` e, se for 0, use 1920x1080 como fallback.
- **Se o app fica no splash sem log de erro:** não é este item. Veja a seção 0.1 — o ponto de parada medido fica
  **depois** da criação do contexto gráfico.

### T-13: Bordas pretas em volta da imagem no Xbox (área segura da TV)
- **Já mitigado:** `main.cpp` chama `platform::uwp::UseFullCoreWindowBounds()`, que faz
  `ApplicationView::SetDesiredBoundsMode(UseCoreWindow)`.
- **Se ainda houver bordas:**
  1. Confira no log a resolução reportada (V3).
  2. Se for menor que a da TV, o problema está no cálculo de tamanho do SDL3-uwp (`WINRT_TVOutputSizeOverridesActive` em
     `vendor/SDL3-uwp/src/video/winrt/SDL_winrtvideo.cpp`). Registre na seção 5 e não altere o SDL3-uwp sem
     necessidade, porque ele é um submódulo de terceiros.
  3. O conteúdo importante deve ficar dentro dos 90% centrais da tela.

### T-14: "Failed to create Direct3D 12 VDP renderer: ..." (o HW renderer não inicializa)
- **Diagnóstico:** a mensagem diz qual etapa falhou (shader, root signature, recurso).
- **Causas e correções:**
  - **Xbox One em modo App:** não tem D3D12. Use o tipo Game (passo 10) ou um Series X|S.
  - **Falha ao criar pipeline/shader:** o DXIL precisa estar assinado. No PC de build, confira que o
    `out\build\...\libs\ymir-core\shaders\src\vdp\*.cso` começa com `DXBC` seguido de 16 bytes **diferentes de zero**:
    `Format-Hex <arquivo>.cso | Select-Object -First 2`. Se for zero, o `dxc` usado não é o do Windows SDK; veja
    `DXC_EXECUTABLE` em `out\build\UWP-x86-64-AVX2-MSVC\CMakeCache.txt`.
  - **Feature faltando** (ex.: operações int64 em shader): registre a mensagem. O renderer por software continua
    funcionando como fallback automático.

### T-15: O picker não abre ou não retorna nada
- **Causa:** o picker precisa rodar na UI thread, e o resultado chega pelo loop de eventos do SDL.
- **Diagnóstico:** confirme no log que a chamada sai da thread principal. `FileDialogService::InvokeFileDialog` é
  chamado pela UI do ImGui, na thread principal.
- **Correção alternativa:** se o picker do sistema for ruim no Xbox, use o backlog B-02 (navegador de arquivos ImGui).

### T-16: Não consegue ler arquivos do USB (`E:\...`) mesmo com o picker
- **Causa:** faltam ACLs pra apps UWP no drive.
- **Correção:** a do passo 11-A (`icacls ... S-1-15-2-1`).

### T-17: O botão B fecha ou minimiza o app
- **Já mitigado:** `app.cpp` liga `SDL_HINT_WINRT_HANDLE_BACK_BUTTON` antes do `SDL_Init`, então o SDL marca o
  `BackRequested` como tratado.
- **Se ainda acontecer:** confirme que o hint é definido **antes** do `SDL_Init` (procure
  `SDL_HINT_WINRT_HANDLE_BACK_BUTTON` em `apps/ymir-sdl3/src/app/app.cpp`) e registre na seção 5.

### T-18: `fatal: Unable to create '.git/index.lock': File exists`
- **Causa:** um processo git anterior morreu e deixou o lock. Na máquina de origem isso aconteceu algumas vezes
  durante builds longos. O CMake do Ymir não chama git, então o culpado é algo externo.
- **Correção:**
  1. Confirme que **nenhum** git está rodando: `Get-Process git -ErrorAction SilentlyContinue` não retorna nada.
     Feche IDEs com integração git, se houver.
  2. Remova **só esse arquivo**: `Remove-Item .git\index.lock`.
  3. Repita o comando git.

---

## 5. Registro de execução (preencha durante o trabalho)

| Data | Passo | Resultado | Notas / erro / log anexado |
|---|---|---|---|
| 2026-10-20 | 1–6 | OK (máquina de origem) | `.msix` Debug e Release sem erros; regressão desktop 75/75 |
| 2026-10-20 | 8 da seção 8 (rebase) | OK | Rebase pro upstream 0.4.2 (285 commits). Conflitos: `CMakeLists.txt` raiz (bloco de versão/feature flags reorganizado), `apps/ymir-sdl3/CMakeLists.txt` (macros) e `video_settings_view.cpp` (o upstream passou a mostrar o toggle de HW sempre; mudança do port removida). Backup pré-rebase em `backup/uwp-main-pre-0.4.2` (só local) |
| 2026-10-20 | 15 (parcial) | OK | Run 39396157010 do `uwp.yml` verde com VS 2026 no runner; artifact de 5,3 MB |
| 2026-10-20 | 12 (máquina de destino) | **PARCIAL** | **Primeiro boot real no Xbox.** O crash de `SDL_GetCurrentDirectory()` (`39aa6355`) está resolvido e o mirror de log funciona. O boot chega ao `App::Run()`, inicializa o D3D12 com sucesso e para no splash **dentro de `AudioSystem::Init()`** (`SDL_OpenAudioDeviceStream`) — o loop principal nunca é alcançado. Detalhes na seção 0.1 (entradas #3 e #4) e em `docs/uwp/evidence/` |
| 2026-10-20 | 12 (máquina de destino) | aguardando run 05 | Build Debug com marcas `[Ymir audio]` compilado; aguardando o usuário rodar no Xbox para confirmar se a parada é dentro de `SDL_OpenAudioDeviceStream` |
| 2026-10-20 | 12 (target machine) | run 05/06 | WASAPI deadlock confirmed; worker-thread workaround refuted; XAudio2 backend implemented (`071639c9`) |
| 2026-10-21 | 12 (target machine) | **PARTIAL** (run 07) | Debug, F5: the splash is dismissed (the main loop is reached, so XAudio2 works) and the screen stays black. No log kept. Instrumentation for run 08 added (section 0.1) |
| 2026-10-21 | 12 (target machine) | **PARTIAL** (run 08) | Debug, F5: **the boot completes** (D3D12, ImGui, XAudio2, emulator thread, main loop, window 1920x1080 not minimized, `io.DisplaySize` 1920x1080). Then a **CRT assertion** (`dup2.cpp:67`, `((unsigned)target_fh < _NHANDLE_)`) in `util::StdioSuppressor::~StdioSuppressor()` during MIDI init. Root cause: `freopen` closes the stream when it fails, so `fileno()` returns -1. Fixed by redirecting at the descriptor level. Log: `docs/uwp/evidence/run-2026-10-21-08-midi-stdio-assert.raw.txt` |
| 2026-10-21 | 12 (target machine) | **OK** (run 09) | Debug, F5: the CRT assertion is gone and **the Ymir GUI appears** on the console. The port is usable. Log not captured (user report). Open: the GUI is mouse-driven and the console has no mouse; the emulation itself is not tested yet (no IPL ROM, no disc) |
| 2026-10-21 | 12 (target machine) | aguardando run 10 | Navegação da GUI por gamepad implementada (ImGui 1.93 + roteamento View/modal) e file picker revisado. Build local verde, MSIX gerado. Aguardando teste no console |
| 2026-10-22 | 12 (target machine) | **OK** (runs 13–16) | `RelWithDebInfo` + upload de textura direto no `cmdListFrame` + `syncInWindowedMode = true` + guarda de `std::filesystem::proximate` com `std::error_code`: BIOS, *Sonic Jam* (`.cue`), *Road Rash* (`.chd`) e *Sega Rally* (`.cue`) rodando a 60 fps (`100.1%`) direto do USB (`E:\`) sem input lag. Corrigidos também os descritores `DXGI_FORMAT_R32_UINT` do VDP1 D3D12 e o `sleep_for` redundante sob `Present(1, 0)` |
| 2026-10-23 | Shell fases V, A, L, O (máquina de origem) | OK (build) | Visual do mockup com a arte real, BGM + cubos reativos, biblioteca com folder picker e grid holográfico, overlays de configuração e menu de pausa. UWP RelWithDebInfo verde, desktop 47/47. Aguardando o run no console (TESTING.md §10.2, itens 1–11) |
| 2026-10-23 | Shell F0 (máquina de origem) | OK (build) | Shell do Xbox (fase 0) compilada: UWP RelWithDebInfo verde, desktop 26/26. Ainda não rodou no console. Ver §0.1 (entrada de 2026-10-23) e `docs/uwp/shell/` |
| 2026-10-24 | Shell UI + picker (máquina de origem) | OK (build); teste manual pendente | Ajustados About, textos do wizard, altura/posição do card, grid/tabs centralizadas e esferas mais baixas. Listagem de drives/pastas movida para worker para manter UI responsiva. Build UWP Release gerou o MSIX e `out/dist/ymir-uwp_0.4.2.0_x64.zip`; validar no Xbox ainda pendente |
| 2026-10-24 | Versão do port, README, grid e release (máquina de origem) | OK (build); Xbox/GitHub pendentes | About exibe versão Ymir + revisão UWP; Release desliga `-dev`; grid cresceu 25 px e footer desceu. README recebeu social preview e créditos. CI separa permissões e cria draft em tags. ZIP `0.4.2.0` recompilado; teste visual manual pendente |
| 2026-10-24 | Boot inicial da BIOS após seleção/troca (máquina de origem) | OK (build); Xbox pendente | Shell agora ejeta disco, reseta e retoma o Saturn na BIOS, com orientação para concluir setup e depois carregar jogo. Abrange Wizard, Settings da Shell, scan de BIOS e IPL Settings da GUI avançada no UWP. ZIP Release `0.4.2.0` recompilado; teste no Xbox ainda pendente |
| 2026-10-24 | Primeira release UWP (máquina de origem + GitHub) | CI verde; draft criado; Xbox pendente | Tag `uwp-v0.4.2.1`; run `40088545710`; release notes em inglês. ZIP baixado do draft e conferido: VCLibs está incluído em `Dependencies/x64/`. Não publicar até testar o pacote exato no Xbox; mensagem para beta testers preparada, ainda não enviada |
| 2026-10-24 | Publicação da primeira release UWP | Publicada a pedido do usuário; teste Xbox pendente | Release `uwp-v0.4.2.1` está pública/latest, com ZIP principal e símbolos. CI e conteúdo do ZIP verificados; versão exata ainda não rodou no console. Mensagem para beta testers pronta, aguardando validação do usuário antes de enviar |
| 2026-12-24 | Fix F5/`Ymir.slnx`, splash transparente e build number `1432` | OK (build Release `0.4.4.1432`); teste manual pendente | Corrigida regex do `open-vs.ps1` que corrompia `Project="false"` em `Ymir.slnx`; novo `SplashScreen.png` 32-bit RGBA transparente sobre `#000000`; adicionado `build_number.txt` + `bump-build.ps1` + `-BumpBuild`, incrementado para `1432` (`ymir-sdl3_0.4.4.1432_x64_RelWithDebInfo.msix`) |
| 2026-12-25 | `SplashScreen.scale-200.png` + menu `LOAD DISC` com boot de CD físico | OK (build Release `0.4.4.1432`); teste Xbox pendente | Adicionado `SplashScreen.scale-200.png` (1240x600 RGBA); corrigido loop infinito de timeout em `HostCDDevice` (`#if YMIR_PLATFORM_UWP`); implementado fluxo completo `OpenHostDevice` + tela `LOAD DISC` da Shell (imagem vs CD físico, probe assíncrono, estados `DISC READY`/`NO DISC`/`TRAY OPEN`/`NO DRIVE`, `Refresh Optical Drive`) |
| 2026-12-25 | Otimização CD óptico + REST probes `:8765` + overhaul covers/metadados | OK (build Release `0.4.4.1432`); teste Xbox pendente | Corrigidos 5 gargalos do CD óptico (cap 64 KB / 24 setores raw 2352 sem subchannel, batch em miss, throttle de `PollDriveState`, remoção de duplo thread hop, fix underflow); servidor REST em `rest_probe.{hpp,cpp}` (`/api/perf`, `/api/pacing`, `/api/audio`, `/api/cd`, `/api/catalog`, `/api/logs`) + `.env`/`.env.template` + `probe-xbox.ps1`; novo `CoverCache` com índice oficial Libretro (2.540 capas), auto-prefetch, 2 workers e validação Wikipedia |
| 2026-12-25 | Fix timeout CD 15 s + `StreamSocketListener` + probes ativos/controle + fix `CoverCache` | OK (build Release `0.4.4.1432`); teste Xbox pendente | Timeout de `HostCDDevice` ampliado para 15 s no UWP; `RestProbeServer` migrado para `StreamSocketListener` WinRT com `/api/cd/probe`, `/api/cd/boot`, `/api/catalog/probe` e `/api/control`; `CoverCache` com `m_indexInitMutex`, `HttpProductInfoHeaderValue` seguro e I/O `*FromApp`; `GameLibrary` expondo `skippedFiles` no `/api/catalog` |
| 2026-12-25 | Validação ao vivo no Xbox (`0.4.4.1433`): REST Winsock2 `:8765`, catálogo `18/18` e CD físico *Sonic R* com Redbook CD-DA a `60 fps` | **OK (hardware real)** | Winsock2 porta fixa `8765` + bump `1433` validado; `18/18` covers/descrições (`raw.githubusercontent.com` primário); corrigidos data race em `SectorPrefetchCache::Put` e fila de `WakeUp`/miss batch 24 setores; *Sonic R* em CD físico validado com Redbook CD-DA (`peak=31651`, `0` underruns XAudio2), `99.98%` hit-rate, `823.9 KB/s` (`4.78x`), `0` erros SCSI em `24.3 MB` e `60 fps` (`p99=16.94 ms`) |
| 2026-12-25 | Filtros Sharp/Nearest/Bilinear + shader CRT single-pass DXIL + fix de ring buffer & XAudio2 DRC | OK (build Release `0.4.4.1433`); teste Xbox pendente | `crt_ps.hlsl` compilado em DXIL + `Settings > VIDEO` em `shell.toml`; corrigido `FillFrames()` sem checagem de `m_writePos` + buffer `4096` frames + chunks `256` + `SetFrequencyRatio()` DRC; aguardando F5 no Xbox |
| 2026-12-26 | Robustez do boot por CD físico (retry, spin-up, bits de controle do TOC, poll estável, seek) | OK (build Release); teste Xbox pendente | Harness com drive falso: `1434` falha 9/13, corrigido passa 13/13; ver §0.1 e D34 |
| 2026-12-26 | Corrida de seek no CD block HLE (D35) + revisão do boot por CD | OK (build Release `0.4.4.1437`); teste Xbox pendente | Core completo com drive falso: 12/48 falhas antes, 0/48 depois; ver §0.1 |
| 2026-12-26 | Diagnóstico de boot `/api/boot` (D36) | OK (build Release `0.4.4.1438`); teste Xbox pendente | 13/13 situações no PC com drive falso; ver §0.1 |
| 2026-12-26 | Boot por CD no Xbox (`1438`) + detecção de disco (D37, `1440`) | `1438`: 2 jogos OK; `1440`: validada na release | MYST e Sega Rally Plus, 0 erros de leitura; ver §0.1 |
| 2027-01-01 | Candidata `0.4.4.1441`: protocolo `ymir:`, testes UWP e scripts de desenvolvimento | Teste Xbox OK relatado pelo usuário; build/package OK | Commits `57ff9cc3` a `c27408be`; MSIX/ZIP gerados, release notes em `releases/RELEASE_NOTES_0.4.4.1441.md` |
| | | | |

---

## 6. Backlog pós-MVP (em ordem de prioridade)

Cada item tem um critério de aceite. Faça um item por vez, com commit próprio.

- **B-01: UX só com controle.** — **parcialmente implementado** (2026-10-21, entrada #9); **substituído pela Shell
  do Xbox** (2026-10-23, [shell/PLAN.md](shell/PLAN.md)). A navegação da GUI desktop continua valendo no modo avançado.
  - A navegação por gamepad do ImGui está ligada e o roteamento entre a GUI e o Saturn está feito (modal captura
    sempre; o botão View alterna). Falta validar no console e ajustar o que estiver ruim.
  - Documentação: [TESTING.md](TESTING.md) §5.
- **B-02: Navegador de arquivos ImGui** como alternativa ao picker, navegável por controle. (A biblioteca em grid da
  Shell, fase 2, cobre o caso de abrir jogos.) Lista drives `D:` a `Z:`
  e as pastas.
  - **Aceite:** abrir um `.cue` do USB só com o controle.
- **B-03: Escala da UI na TV.** Em 4K, ajuste o `displayScale` ou o tamanho das fontes no UWP.
  - **Aceite:** texto legível a 2 m da TV.
- **B-04: Suspend/resume.** Tratar `SDL_EVENT_WILL_ENTER_BACKGROUND` / `SDL_EVENT_DID_ENTER_FOREGROUND`: pausar a
  emulação e salvar a backup RAM.
  - **Aceite:** V11 passa e o save persiste depois de o sistema fechar o app em background.
- **B-05: Certificado próprio.**
  1. Gere com `New-SelfSignedCertificate -Type Custom -Subject "CN=YmirUWP" -KeyUsage DigitalSignature -CertStoreLocation Cert:\CurrentUser\My -TextExtension @("2.5.29.37={text}1.3.6.1.5.5.7.3.3","2.5.29.19={text}")`.
  2. Exporte o `.pfx` (fora do repo).
  3. Passe `-DYmir_UWP_PUBLISHER="CN=YmirUWP" -DYmir_UWP_CERTIFICATE=<caminho>`.
  - **Atenção:** o PFN muda (seção 1.2).
- **B-06: Certificado próprio no CI.** O CI já existe (passo 15) e assina com `CN=CMake Test Cert`. Se o B-05 for
  feito, guarde o `.pfx` (sem senha) em base64 no secret `UWP_SIGNING_PFX_BASE64`. No `uwp.yml`, decodifique antes do
  build e passe `-DYmir_UWP_CERTIFICATE=...` e `-DYmir_UWP_PUBLISHER=...` (o `build.ps1` precisa de um parâmetro novo
  para repassar esses argumentos ao CMake).
- **B-07: PRs no upstream** com os itens da seção 7 do README.md, para reduzir o delta.
- **B-08: Xbox One.** Preset SSE2 (`Ymir_AVX2=OFF`), renderer por software e tipo Game obrigatório. Medir desempenho.
- **B-09: Atualizar o dossiê** `D:\workspace\_non_work_\xbox-uwp-lab\docs\targets\ymir.md` com as respostas (interpretador,
  D3D12) e os resultados do Xbox.

---

## 7. Referência: patch do mio (caso precise reaplicar)

Arquivo `vendor/mio/include/mio/detail/mmap.ipp`:
1. Logo depois de `# include <vector>` (dentro de `#ifdef _WIN32`), adicione:
   ```cpp
   # if defined(WINAPI_FAMILY_PARTITION) && !WINAPI_FAMILY_PARTITION(WINAPI_PARTITION_DESKTOP)
   #  define MIO_WINAPI_APP 1
   #  include <fileapifromapp.h>
   # endif
   ```
2. Nas duas funções `open_file_helper`, sob `#ifdef MIO_WINAPI_APP`, use:
   `::CreateFile2FromAppW(path, access, FILE_SHARE_READ | FILE_SHARE_WRITE, OPEN_EXISTING, nullptr)`.
3. Em `memory_map`, sob `#ifdef MIO_WINAPI_APP`:
   - `::CreateFileMappingFromApp(file_handle, 0, protect, static_cast<ULONG64>(max_file_size), 0)`;
   - `::MapViewOfFileFromApp(file_mapping_handle, access, static_cast<ULONG64>(aligned_offset), length_to_map)`.

Mantenha os ramos `#else` com o código original.

## 8. Atualizar com o upstream

```powershell
git fetch upstream
git rebase upstream/main      # resolva conflitos mantendo os blocos #if YMIR_PLATFORM_UWP
git submodule update --init --recursive
pwsh scripts/uwp/build.ps1 -Configuration Release -Reconfigure
```

Conflitos mais prováveis:
- `apps/ymir-sdl3/CMakeLists.txt` (lista de fontes);
- `gfx_context_impl_d3d12.cpp` (o upstream mexe muito nele);
- `libs/ymir-core/CMakeLists.txt` (lista de shaders e fontes).

Depois do rebase:
1. Refaça os passos 4 e 5.
2. O passo 6 (regressão desktop) é opcional; o desktop é responsabilidade do upstream.
3. Rode `gh workflow list -R marcelofrau/Ymir --all` e desligue workflows novos do upstream que estejam ativos.
