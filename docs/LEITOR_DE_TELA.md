# Leitor de tela (Orca + Speech Dispatcher)

A Lupa Linux pode ser também um **leitor de tela**: ela gerencia o [Orca](https://wiki.gnome.org/Projects/Orca)
(que faz a leitura da interface) e um [Speech Dispatcher](https://www.freebsoft.org/speechd) próprio
(que fala). A lupa é o "painel de controle"; o trabalho de leitura é feito pelo Orca, um projeto
maduro e mantido pela comunidade GNOME.

O recurso funciona **mesmo com o zoom desligado** — não é preciso ampliar nada para ouvir a tela.

## Como ligar

- Pelo atalho global padrão: **Super + Alt + Enter** (configurável em `[Atalhos] → ScreenReaderToggle`).
- Pela aba **Leitor de tela** da janela de configurações: botão *Ligar leitor* / *Desligar leitor*.
- Pelo terminal: tecla `l` e Enter (com a lupa aberta no terminal).
- automaticamente com a lupa: marque *Iniciar o leitor junto com a lupa* na aba ou use
  `ScreenReaderAutoStart = true`.

O leitor **sempre começa desligado** (salvo a opção de autostart) e **é encerrado quando a lupa fecha**.
Ao ligar, o Orca anuncia "Leitor de tela ativado"; ao desligar, "Leitor de tela desativado".

A caixa de seleção *AppAccessibility* é ligada automaticamente enquanto o leitor está ativo, para que
navegadores exponham o texto da página via AT-SPI.

## Vozes e fala

| Opção | Padrão | Observação |
|---|---|---|
| Módulo | `espeak` | `espeak` (leve, funciona sem download) ou `piper` (voz neural). |
| Voz | `brazil` | Voz pt-BR do espeak embutida no AppImage. |
| Velocidade / Tom / Volume | 50 / 50 / 80 | Escala 0–100. O Piper não altera o tom. |

- A lista de vozes é preenchida com o que o Speech Dispatcher oferece, filtrado para português; a voz
  **`cadu`** (pt-BR, neural, licença CC0) aparece quando o AppImage é usado. Escolha `piper` no
  módulo e `cadu` na voz para usá-la.
- O campo de voz é editável: dá para digitar o nome de uma voz de **terceiros** instalada no sistema
  (por exemplo `brazil+female2`, ou um módulo adicional do Speech Dispatcher).
- **Testar voz** fala uma frase mesmo com o leitor desligado: o daemon de fala sobe junto com a lupa.
- `Orca + Espaço → Vozes` abre as preferências do Orca para ajustar pronúncias, ponto de fala etc.

Tudo o que é digitado na aba é convertido para o formato do Orca e para o Speech Dispatcher. Mudanças
em voz/módulo reiniciam o leitor automaticamente quando ele está ligado.

## Atalhos do Orca

O modificador do Orca é **Insert** ou **CapsLock**. A lupa usa Super+Alt+Enter para ligar/desligar;
os comandos de leitura são do próprio Orca:

| Atalho | Função |
|---|---|
| Orca + Espaço | Preferências (voz, velocidade, atalhos, verbosidade) |
| Orca + S | Silenciar / voltar a falar |
| Orca + V | Alternar nível de detalhes da fala |
| Orca + H | Modo aprender (ouça o que cada tecla faz) |
| Orca + F12 | Ativar/desativar navegação por cursor de texto |
| Teclado numérico `+` | Ler tudo a partir do cursor |
| Teclado numérico `Enter` | "Onde estou": janela, foco e posição do cursor |
| Orca + seta para cima/baixo | Ler linha anterior / próxima |
| Orca + seta esquerda/direita | Ler palavra anterior / próxima |
| Orca + 1 … 9 | Navegar por títulos, link, botão etc. (modo estrutural) |
| Orca + Tab | Percorrer itens interativos |
| Orca + F11 | Ler a janela inteira |

Em teclados de notebook, **Orca + ;** lê tudo e **Orca + Enter** diz "onde estou". A lista completa de
atalhos, inclusive a troca de teclas, está em **Orca + Espaço → Atalhos**. O Orca também pode ser
usado com o teclado numérico em modo de revisão (sem mover o cursor do aplicativo).

> **Atenção:** o Orca usa **Insert/CapsLock** como modificador, não Super. O atalho da lupa é só para
> ligar/desligar; depois disso, quem controla a leitura é o Orca.

## Linha de comando

```sh
./Leitor_Lupa --leitor-status       # imprime on/off
./Leitor_Lupa --leitor-vozes        # lista vozes (module, idioma, variante)
./Leitor_Lupa --leitor-testar-voz   # fala um texto curto com a voz configurada
```

Os comandos usam um daemon temporário e não ligam o leitor. `make test` verifica as opções e os
atalhos sem precisar de servidor gráfico.

## O que está dentro do AppImage

- Orca 48.1 com **Python 3.13 + PyGObject + typelibs próprios** (o AppImage não depende do
  `python3-gi` do sistema para o leitor);
- Speech Dispatcher 0.12.0 com módulos `sd_espeak`, `sd_generic` e `sd_dummy`;
- dados clássicos do espeak com a voz `brazil` (pt-BR);
- Piper com a voz **cadu** (pt-BR, CC0, ~61 MB) e o adaptador `piper-sd`;
- licenças e [oferta de código-fonte](../packaging/SOURCE_OFFER.txt) em `LICENSES/`.

O daemon do Speech Dispatcher roda num **socket isolado** (`$XDG_RUNTIME_DIR/lupa_linux/speechd.sock`)
com configuração gerada pela lupa. Isso evita conflito com o Speech Dispatcher do sistema e com outra
instância do leitor. O Orca é iniciado com `orca --replace`: se já houver outro Orca rodando, ele é
substituído.

Serviços do sistema continuam sendo necessários e **não podem ser embutidos**: X11, AT-SPI/D-Bus
(acessibilidade), PulseAudio/PipeWire (áudio) e os plugins de áudio do Speech Dispatcher instalados
no host.

## Limitações da v1

- **Braille fica fora da v1**: o AppImage não inclui suporte a braille.
- Wayland não é suportado pela lupa; use uma sessão X11.
- A voz Piper não altera tom; use a velocidade para ajustar a cadência.
- Vozes instaladas apenas no Speech Dispatcher do sistema não aparecem na lista do AppImage; nesse
  caso, use o Speech Dispatcher do sistema ou instale o módulo no perfil isolado da lupa.

## Licenças

A Lupa Linux é MIT. Os componentes embutidos têm licenças próprias: Orca e PyGObject LGPL-2.1+,
Speech Dispatcher GPL-2+, Piper GPL-3+, voz cadu CC0, Python PSF. Os textos estão em `LICENSES/`
dentro do AppImage e no repositório usado para gerá-lo.
