<h1 align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/images/logo-dark.svg">
    <img src="docs/images/logo-light.svg" width="420" alt="Galantis Libre Search">
  </picture>
</h1>

<p align="center">Busca nativa para o CutefishOS.</p>

<p align="center"><a href="README.md">English</a> · <b>Português (Brasil)</b></p>

Use o atalho, digite e abra aplicativos, arquivos, ações do sistema e itens copiados. Escrita em C++20 com o toolkit do Cutefish.

| Elegante (padrão) | Moderno |
|---|---|
| ![Grade de aplicativos no estilo Elegante](docs/images/elegant.pt-BR.png) | ![Campo de busca, quatro botões de modo e grade de aplicativos no estilo Moderno](docs/images/modern.pt-BR.png) |

## Recursos

- **Aplicativos:** do sistema, Flatpak, Snap e Reef. Os aplicativos do macOS instalados pelo Reef mostram o próprio ícone e a versão.
- **AppImages:** os que estão soltos em uma pasta aparecem com nome, versão e ícone. `Enter` abre, depois que você permite cada um, e `Ctrl+Enter` mostra a pasta. As preferências listam os permitidos, e a permissão de cada um pode ser removida.
- **Arquivos:** busca por nome e conteúdo de texto, com miniaturas e prévia.
- **Ações:** bloquear a tela, capturar a tela, esvaziar a lixeira e outras.
- **Área de transferência:** encontre e reutilize o que você copiou.
- **Calculadora:** contas, conversão de unidades e dicionário.
- **Atualizações:** as novas versões são baixadas e apresentadas em uma janela com o que mudou. Elas também podem ser instaladas automaticamente, ou não ser procuradas.

<p align="center">
  <img src="docs/images/reef.pt-BR.png" width="527" alt="Ghostty e Rex, dois aplicativos do macOS instalados pelo Reef, nos resultados da busca">
</p>

<p align="center">
  <img src="docs/images/appimage.pt-BR.png" width="527" alt="Três AppImages soltos em uma pasta, com ícone e versão, nos resultados da busca">
</p>

<p align="center">
  <img src="updates/0.6.5/wave.pt-BR.webp" width="620" alt="A janela que pergunta se um AppImage pode abrir: uma onda de luz com as cores do papel de parede traz o conteúdo de cima para baixo">
</p>

<p align="center">
  <img src="docs/images/preferences-appimages.pt-BR.png" width="620" alt="A lista dos AppImages permitidos nas preferências, cada um com o ícone, o lugar e um botão para remover">
</p>

<p align="center">
  <img src="docs/images/news-window.pt-BR.png" width="600" alt="A janela que apresenta uma nova versão, com uma imagem, o que mudou e o botão de atualizar">
</p>

O índice e o histórico ficam no seu computador. O dicionário on-line e a busca na web só usam a internet quando você pede, e uma nova versão é procurada uma vez por dia. Tudo isso pode ser desativado. Veja [Segurança e privacidade](docs/SECURITY.md) (em inglês).

## Requisitos

Feita para o CutefishOS. Também funciona no Debian 13 (amd64) em uma sessão Wayland do Cutefish, com `cutefish-toolkit`, `cutefish-compositor` e `cutefish-core` instalados do [repositório do Cutefish](https://download.cutefish.org/).

## Instalação

Baixe o `.deb` em [Releases](https://github.com/fabriciort/galantis-libre-search/releases) e, na mesma pasta, execute:

```bash
sudo apt install ./galantis-libre-search_0.6.5_amd64.deb
```

Saia da sessão, entre de novo e pressione `Super+Espaço`. As próximas versões chegam pela própria busca.

## Atalhos

| Tecla | Ação |
|---|---|
| `Super+Espaço` | Abrir ou fechar (`Alt+Espaço` se já estiver em uso) |
| `Ctrl+1` a `Ctrl+4` | Aplicativos, arquivos, ações, área de transferência |
| `Ctrl+0` | Buscar em tudo |
| `Enter` | Abrir |
| `Ctrl+Enter` | Mostrar na pasta |
| `Ctrl+Y` | Prévia |
| `Tab` | Aceitar a sugestão |
| `/` | Filtrar por tipo |
| `Ctrl+K` | Definir uma tecla rápida para uma ação |
| `?` | Ajuda |
| `Esc` | Voltar ou fechar |

O estilo, o idioma, as pastas e o atalho global podem ser alterados em **Preferências da Busca**.

<p align="center">
  <img src="updates/0.6.4/preferences.pt-BR.webp" width="620" alt="A seção Aparência das preferências: uma pequena área de trabalho em que a busca abre, encontra e inicia um aplicativo, e imagens para escolher o estilo e o tema">
</p>

## Compilação

```bash
sudo apt install cutefish-toolkit cutefish-core cmake g++ gettext pkg-config \
  libsqlite3-dev libsquashfs-dev libpipewire-0.3-dev libssl-dev liblzma-dev libegl-dev libgles-dev fonts-inter media-types
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"
ctest --test-dir build --output-on-failure
./build/build_deb
```

O pacote é gerado em `dist/`. Os testes exigem o locale `en_US.UTF-8`.

## Documentação

Em inglês: [Arquitetura](docs/ARCHITECTURE.md) · [Segurança e privacidade](docs/SECURITY.md) · [Visual](docs/VISUAL.md) · [Compositor](docs/COMPOSITOR.md) · [Mudanças](CHANGELOG.md)

Relatos de erros, código e traduções são bem-vindos. Veja [CONTRIBUTING.md](CONTRIBUTING.md).

## Licença

[BSD-3-Clause](LICENSE). O Galantis é um projeto independente, sem afiliação com o Cutefish.
