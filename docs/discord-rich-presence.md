# Majora ReMasked — Discord Rich Presence

Base: `release-0.4.8`, tag `v0.4.8`, commit
`b87b2818f5768d51ba93b3502fc616ae1b55412f`. Integração local e opcional, desligada
por padrão. Extraia o pacote Linux completo em uma pasta gravável separada.
Mantenha `Majora-ReMasked.AppImage`, `tools`, `runtime`, `resources` e as licenças
juntos. Use seu próprio cartucho compatível. O pacote não inclui ROM nem saves.

## Configuração

1. Entre no [Discord Developer Portal](https://discord.com/developers/applications)
   e escolha **New Application**. Use o nome **Majora ReMasked**. Esse cadastro
   determina o nome mostrado pelo Discord. Em **General Information**, copie o
   **Application ID** como texto. Não crie um bot nem forneça tokens ou Client Secret.
2. Em **Rich Presence → Art Assets** (em algumas versões, **Rich Presence → Assets**),
   envie imagens PNG quadradas, preferencialmente 1024 × 1024, que você tenha
   direito de usar. Confira as chaves exatas abaixo, salve e aguarde a propagação.
   O ícone geral do aplicativo e os assets do Rich Presence são configurações distintas.
3. Abra **Settings → Discord Rich Presence** no launcher ou no menu do jogo.
   Cole o ID, confirme o campo saindo dele e ative **Enable Rich Presence**.
   Ajuste localização, ciclo/horário, corações/rupias e tempo de sessão.
   O ID é público; a validação local só verifica o formato numérico.
4. No Discord desktop, permita compartilhar atividades em **Privacidade de atividade**.
   Confira seu perfil. Se abrir o Discord depois do jogo, aguarde a reconexão.
   A versão web não oferece o socket IPC local.

| Chave | Imagem a cadastrar |
|---|---|
| `majora_remasked` | Arte principal do seu aplicativo |
| `link_human` | Forma humana |
| `link_deku` | Forma Deku |
| `link_goron` | Forma Goron |
| `link_zora` | Forma Zora |
| `link_fierce_deity` | Forma Fierce Deity |

Os assets ficam hospedados na aplicação Discord. Chaves ausentes podem deixar
ícones e seus textos indisponíveis. O Discord controla como cada cliente renderiza
os dados. `details` contém **The Legend of Zelda: Majora's Mask 3D**; `state`
contém o estado ou, por exemplo, **South Clock Town • Final Day • 18:30**.
Passe o mouse sobre a imagem principal para ver corações e rupias e sobre a
secundária para ver a forma. O tempo real começa ao iniciar a emulação, continua
durante pausas e reinicia na próxima sessão. O launcher mostra **Main menu**.
Estados breves podem ser agrupados: intervalos de pelo menos 15 segundos entre
atividades, sem reenviar conteúdo idêntico. Desativar ou sair limpa a atividade
e fecha a conexão. Voltar ao launcher mantém a presença de menu.

As preferências ficam em `[DiscordRichPresence]` de `desktop-native.ini` antes
do primeiro preparo e de `user/config/qt-config.ini` após a migração normal do
launcher. A prévia EUR mantém seu diretório separado. Não envie esses arquivos
inteiros em relatos de problema.

## Linux e diagnóstico

Qt Network usa `QLocalSocket` assíncrono no loop Qt. Busca `discord-ipc-0` até
`discord-ipc-9` nos diretórios de runtime e temporários, inclusive
`$XDG_RUNTIME_DIR/app/com.discordapp.Discord/` para Flatpak. O socket precisa
estar acessível ao mesmo usuário. Não é preciso iniciar serviço, criar link ou
executar scripts para a presença. Wayland e X11 usam o mesmo IPC. Para conferir
os caminhos comuns no fish, use `ls -l $XDG_RUNTIME_DIR/discord-ipc-0` e
`ls -l $XDG_RUNTIME_DIR/app/com.discordapp.Discord/discord-ipc-0`.
Se não aparecer, verifique também o ID, o compartilhamento de atividades e se
o cliente Discord está ativo. Para abrir sem FUSE, use
`env APPIMAGE_EXTRACT_AND_RUN=1 ./Majora-ReMasked.AppImage`.

## Fontes dos dados e limites

O build Linux oficial mantém `ENABLE_DISCORD_RPC=OFF`. O backend legado
`src/citra_qt/discord_impl.cpp` depende da identidade fixa do Azahar e só
exibe o título. O submódulo `discord-rpc` procura um diretório Unix e não
acumula leituras parciais. A integração específica reaproveita `DiscordInterface`,
o ciclo de vida Qt, as preferências do launcher e o callback do emulador.
`ENABLE_REMASKED_DISCORD` habilita o backend próprio em builds desktop Qt com
`ENABLE_MM3D_GAME_FOLDER`. Para excluí-lo, configure `-DENABLE_REMASKED_DISCORD=OFF`.

O callback em `src/core/cheats/cheats.cpp` lê somente palavras mapeadas no
processo emulado e entrega uma cópia sincronizada. O cliente IPC nunca acessa
memória do jogo. A presença não invoca cheats nem escreve no jogo.
`src/mm3d/presence_state.h` usa as assinaturas de `simple_cheats.h`, a cadeia
de contexto e ator de `form_camera.h` e os campos de `death_penalties.h`.
O arquivo `resources/mm3d/project-restoration/SOURCE.tar.gz` (revisão `8bb2a7b`)
documenta os estados em `source/game/states/state.h`, as cenas em `scene.h`,
a pausa em `context.h`, as formas em `player.h` e o relógio em `common_data.h`.
O dia vem do contador do jogo; a meia-noite reinicia o relógio, não o dia.
O código aguarda observar a seleção de arquivo antes de publicar dados de jogo,
pois a demonstração do título também usa `Play`. Cenas sem nome confirmado,
valores inválidos e amostras expiradas são omitidos.

O launcher verifica os dumps Rev 1 de `resources/mm3d/supported-rom.json`.
USA `0004000000125500` exige ainda as assinaturas Restoration. EUR
`0004000000125600` exige a prévia regional, a mesma impressão SHA-256 do
executável Restoration já conhecida pelo loader e as assinaturas em execução.
Se o binário divergir, a presença fica em **Game running**, com pausa do
emulador, tempo opcional e os estados do launcher. Não há tabela de endereços
EUR independente. Os testes usam amostras sintéticas; confirme ambos os dumps
em hardware real antes de considerar os campos validados em jogo.

## Reaplicação

Guarde o patch fora da árvore de trabalho. Escolha a tag mais recente que tenha
publicado um pacote Linux x86_64 e use um checkout limpo. Exemplo no fish:

```fish
git fetch origin --tags
git switch -c feature/discord-next v0.4.8
git submodule update --init --recursive
git apply --check /caminho/discord-rich-presence.patch
git apply --3way /caminho/discord-rich-presence.patch
git diff --cached --check
```

Substitua a tag pelo destino. Se o teste falhar, revise os conflitos antes de
compilar. Confira `src/core/loader/ncch.cpp`, `src/core/cheats/cheats.cpp`,
os dois menus e os eventos de `GMainWindow`. Compare novamente as assinaturas,
as estruturas e os IDs com o Restoration da nova versão; mantenha o modo
simplificado em caso de divergência. Não force um hash ou deslocamento.

Siga `.github/workflows/mm3d-deck-test.yml` e `tools/mm3d/deck/build-ci.sh`
no ambiente oficial. Em uma árvore já configurada:

```fish
cmake --build build-deck --parallel 4
ctest --test-dir build-deck --output-on-failure
cmake --build build-deck --target bundle --parallel 4
python3 tools/mm3d/package_deck.py build-deck/bundle/azahar.AppImage artifacts/novo-pacote.tar.gz
python3 tools/mm3d/check_release_privacy.py artifacts/novo-pacote.tar.gz
python3 tools/mm3d/linux/smoke_setup.py artifacts/novo-pacote.tar.gz
```

O empacotador exige um arquivo de saída novo e o runtime produzido por
`python3 tools/mm3d/build_desktop_tp_runtime.py`. O teste `remasked_discord`
usa um servidor IPC temporário no Linux. Para validação manual, compare o HUD
com o perfil em cada região, incluindo mudança de dia, transformação, pausa,
retorno ao menu, fechamento e reinício do Discord. Teste cada opção de privacidade.
Este patch foi produzido com assistência de IA para uso local. Consulte a
política do projeto antes de qualquer proposta de contribuição.
