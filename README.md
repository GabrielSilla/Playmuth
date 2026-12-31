<p align="center"><img src="playmuth-banner.png" alt="Playmuth" width="640"></p>

# Playmuth

[English](#english) · [Português (Brasil)](#português-brasil)

## English

**FH3 expansions on this branch** — See the [Hot Wheels and Blizzard Mountain installation guide](docs/FH3_EXPANSIONS.md) for the required build, Windows conversion, PS5 setup and known issues. Use this branch's build for expansion support.

Playmuth runs the [Azimuth](https://almost-there-games.itch.io/azimuth) engine on PS5 as a native homebrew app, with DualSense support for **Forza Horizon 2** and **Forza Horizon 3**.

This is an independent, unofficial project. Bring your own copies of Azimuth and the game. Neither is included in the Playmuth package.

### Installation

You'll need a PS5 that can run homebrew, an app manager that can register homebrew folders (such as ShadowMountPlus), and a Windows PC for the initial Azimuth setup. Playmuth accepts Azimuth 0.9.7, 1.0.2, and 1.0.4. Use **Azimuth 1.0.4** for Forza Horizon 3.

1. **Download Playmuth.** Get the latest `Playmuth-<version>.zip` from [Releases](../../releases) and extract it on your PC. The `-source.zip` archive contains the source code.
2. **Install Playmuth on your PS5.** Copy the entire `FAKE78002` folder to `/data/homebrew/FAKE78002`. Preserve the execute permissions on `eboot.bin`, `sce_module/libc.prx`, and `radv/libvulkan.prx`, then register the app with your homebrew manager.
3. **Set up Azimuth on your PC.** Put `azimuth.exe`, the matching `data` folder, and your game folder together. Run `azimuth.exe`, create your user profile, and select the game folder in the launcher. Close Azimuth to save the settings.
4. **Copy the configured folder to your PS5.** Transfer everything, including the game and the generated settings, to `/data/PC/FH2` on the internal SSD. Use this path for **both games**, including Forza Horizon 3. Check that `azimuth.exe` is directly inside `/data/PC/FH2`. If `azimuth.ini` contains an absolute path to the game, update it to the PS5 location. Azimuth sees `/data/PC/FH2` as `E:\PC\FH2`, so a game folder called `Game` would be at `E:\PC\FH2\Game`.
5. **Install fonts if you use Azimuth 0.9.7.** Copy `arial.ttf` and `arialbd.ttf` from your Windows installation to `/data/azimuth-ps5/fonts/`. Skip this step on 1.0.2 or 1.0.4.
6. **Launch the game.** Open Playmuth from the PS5 home screen and use the DualSense to start the game in the Azimuth launcher.

### Optional Forza XB1 Extra Options 0.6.1

Use **Azimuth 1.0.4** and a Playmuth build with Extra Options support. The mod is a separate download. Playmuth checks the DLL against the supported build and starts normally when the mod is absent.

1. Close Playmuth and back up your saves, settings and existing mods.
2. Download [Forza_XB1_Extra_Options_0.6.1-Azimuth.zip](https://github.com/RokkuDayo/ForzaHorizon2_ExtraOptions/releases/download/Azimuth_v1.0.4/Forza_XB1_Extra_Options_0.6.1-Azimuth.zip) from RokkuDayo's [Azimuth release](https://github.com/RokkuDayo/ForzaHorizon2_ExtraOptions/releases/tag/Azimuth_v1.0.4).
3. Extract the ZIP on your PC. Copy its contents directly beside the active `azimuth.exe` on PS5. Playmuth checks `/data/PC/FH2/` first, then `/data/azimuth-ps5/`. Use the folder containing your configured engine. Merge the `mods` folder and keep any customized INI settings.

```text
<Azimuth folder>/
  azimuth.exe
  winmm.dll
  FH2_ExtraOptions.ini
  FH3_ExtraOptions.ini
  FM5_ExtraOptions.ini
  mods/
    Forza Horizon 2/
    Forza Horizon 3/
    Forza Motorsport 5/
```

4. Launch FH2 and check the HUD menu for FOV sliders, or launch FH3 and check the HUD and Video menus. Look for `FH2_ExtraOptions.log` or `FH3_ExtraOptions.log` beside the DLL. Rename `winmm.dll` to `winmm.dll.disabled` while Playmuth is closed to disable the mod.

PS5 testing confirmed FH2 FOV settings survive a restart, Formula E add-on cars appear in the Autoshow, and FH3's extended menus and vehicle controls work. The loader supports the bundled FH2 Garage Revving and Weather Control DLLs. Their in-game effects and FM5 features still need verification. Playmuth blocks NoPause and Groove Music Radio on PS5.

### Troubleshooting

When opening an issue, include your Playmuth and Azimuth versions and attach `title.txt` and `host.txt` from `/data/azimuth-ps5/`, plus `data/logs/azimuth.log` from the Azimuth folder. If you already relaunched Playmuth, the previous host log is `host-anterior.txt`.

### Development and license

Playmuth loads the original `azimuth.exe` and implements the Windows APIs it needs. It translates D3D12 to Vulkan with vkd3d-proton and runs Vulkan on Mesa's RADV driver for PS5.

See the [build guide](title/README.md), [implemented Windows APIs](docs/APIS_IMPLEMENTADAS.md), [PS5 knowledge base](docs/BASE_DE_CONHECIMENTO_PS5.md), [project overview](docs/PROJETO.md), and [changelog](HISTORICO_DE_ALTERACOES.md). These documents are in Portuguese.

Playmuth is licensed under [GPL-3.0-or-later](LICENSE). Third-party licenses are in the release package's `licenses` folder. Source code is available in this repository and attached to each release.

---

## Português (Brasil)

**Expansões do FH3 nesta branch** — Consulte o [guia de instalação de Hot Wheels e Blizzard Mountain (em inglês)](docs/FH3_EXPANSIONS.md) para preparar os arquivos no Windows e configurar o PS5. Use a versão compilada desta branch para jogar as expansões.

O Playmuth roda o motor [Azimuth](https://almost-there-games.itch.io/azimuth) no PS5 como um aplicativo homebrew nativo, com suporte ao DualSense no **Forza Horizon 2** e no **Forza Horizon 3**.

Este é um projeto independente e não oficial. Use suas próprias cópias do Azimuth e do jogo. Eles não vêm no pacote do Playmuth.

### Instalação

Você precisa de um PS5 com suporte a homebrew, um gerenciador que registre aplicativos em pasta (como o ShadowMountPlus) e um PC com Windows para configurar o Azimuth. O Playmuth aceita o Azimuth 0.9.7, 1.0.2 e 1.0.4. Para o Forza Horizon 3, use o **Azimuth 1.0.4**.

1. **Baixe o Playmuth.** Pegue o `Playmuth-<versão>.zip` mais recente em [Releases](../../releases) e extraia no PC. O arquivo `-source.zip` contém o código-fonte.
2. **Instale o Playmuth no PS5.** Copie a pasta `FAKE78002` inteira para `/data/homebrew/FAKE78002`. Mantenha a permissão de execução de `eboot.bin`, `sce_module/libc.prx` e `radv/libvulkan.prx` e registre o aplicativo no gerenciador de homebrew.
3. **Configure o Azimuth no PC.** Coloque o `azimuth.exe`, a pasta `data` da mesma versão e a pasta do jogo juntos. Abra o `azimuth.exe`, crie seu perfil de usuário e selecione a pasta do jogo no launcher. Feche o Azimuth para salvar as configurações.
4. **Copie a pasta configurada para o PS5.** Transfira tudo, incluindo o jogo e as configurações geradas, para `/data/PC/FH2` no SSD interno. Use esse caminho para **os dois jogos**, inclusive o Forza Horizon 3. Confira se o `azimuth.exe` ficou diretamente em `/data/PC/FH2`. Se o `azimuth.ini` tiver um caminho absoluto para o jogo, ajuste-o para o local no PS5. O Azimuth enxerga `/data/PC/FH2` como `E:\PC\FH2`, então uma pasta chamada `Jogo` ficaria em `E:\PC\FH2\Jogo`.
5. **Instale as fontes se usar o Azimuth 0.9.7.** Copie `arial.ttf` e `arialbd.ttf` da sua instalação do Windows para `/data/azimuth-ps5/fonts/`. Pule essa etapa nas versões 1.0.2 e 1.0.4.
6. **Inicie o jogo.** Abra o Playmuth no menu do PS5 e use o DualSense para iniciar o jogo no launcher do Azimuth.

### Forza XB1 Extra Options 0.6.1 (opcional)

Use o Azimuth 1.0.4. Feche o Playmuth, faça backup dos saves e das configurações e baixe o [pacote para Azimuth](https://github.com/RokkuDayo/ForzaHorizon2_ExtraOptions/releases/download/Azimuth_v1.0.4/Forza_XB1_Extra_Options_0.6.1-Azimuth.zip). Copie `winmm.dll`, os três arquivos INI e a pasta `mods` para a pasta do `azimuth.exe` em uso (`/data/PC/FH2/` ou `/data/azimuth-ps5/`). Preserve as configurações e os mods existentes. Confira os ajustes de FOV no menu HUD do FH2. NoPause e Groove Music Radio ficam bloqueados no PS5.

### Solução de problemas

Ao abrir uma issue, informe as versões do Playmuth e do Azimuth e anexe `title.txt` e `host.txt` de `/data/azimuth-ps5/`, além de `data/logs/azimuth.log` da pasta do Azimuth. Se já abriu o Playmuth de novo, o log anterior do host fica em `host-anterior.txt`.

### Desenvolvimento e licença

O Playmuth carrega o `azimuth.exe` original e implementa as APIs do Windows que ele usa. O vkd3d-proton traduz D3D12 para Vulkan, que roda no driver RADV do Mesa para PS5.

Veja o [guia de compilação](title/README.md), as [APIs do Windows implementadas](docs/APIS_IMPLEMENTADAS.md), a [base de conhecimento do PS5](docs/BASE_DE_CONHECIMENTO_PS5.md), a [visão geral do projeto](docs/PROJETO.md) e o [histórico de alterações](HISTORICO_DE_ALTERACOES.md).

O Playmuth é distribuído sob a licença [GPL-3.0-or-later](LICENSE). As licenças de terceiros estão na pasta `licenses` do pacote. O código-fonte está neste repositório e também acompanha cada release.
