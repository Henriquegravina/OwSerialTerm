# OwSerialTerm

[English](README.md) · **Português (Brasil)**

Terminal serial para Linux em que você e uma IA (Claude Code, por exemplo) usam
a **mesma porta ao mesmo tempo**, e você vê tudo o que acontece.

![Janela do OwSerialTerm](docs/screenshot-pt_BR.png)

| Na tela         | Origem                                          |
|-----------------|-------------------------------------------------|
| azul            | o que você enviou                               |
| vermelho        | o que a IA, scripts ou o `owsterm` enviaram     |
| cores do tema   | resposta do dispositivo                         |

## Recursos

- Emulação de terminal pelo [QTermWidget](https://github.com/lxqt/qtermwidget),
  com os esquemas de cores dele e os do Konsole instalados no sistema.
- Porta, velocidade, bits, paridade e controle de fluxo; DTR, RTS, BREAK;
  reconexão automática quando o adaptador USB volta.
- Servidor MCP e cliente de linha de comando para IAs e scripts.
- Você decide o que a IA pode enviar: **Livre**, **Confirmar cada envio**
  (padrão) ou **Bloqueado**.
- Eco do dispositivo pintado com a cor de quem enviou, ou eco local.
- Interface em inglês e português do Brasil; dá para adicionar outros idiomas.

## Compilar

Dependências no Fedora:

```sh
sudo dnf install cmake ninja-build gcc-c++ qt6-qtbase-devel qt6-qtserialport-devel \
    qt6-qttools-devel qt6-linguist qtermwidget-devel qt6-qttranslations
```

Em outras distribuições, instale os equivalentes: Qt 6 (Widgets, SerialPort,
Network, LinguistTools), QTermWidget para Qt 6, CMake 3.21+ e um compilador
C++20.

```sh
cmake -S . -B build -G Ninja
cmake --build build
ctest --test-dir build        # usa uma serial simulada, não toca nas suas portas
```

Instalação opcional em `~/.local`: `cmake --install build --prefix ~/.local`

Para abrir `/dev/ttyUSB*` e `/dev/ttyACM*`, seu usuário precisa estar no grupo
`dialout` (`sudo usermod -aG dialout $USER` e entre novamente na sessão).

## Usar

```sh
./build/owserialterm                        # escolha porta e velocidade na janela
./build/owserialterm /dev/ttyUSB0 -b 115200
```

| Controle        | Função |
|-----------------|--------|
| **Envio da IA** | Vale para tudo que chega pela API. A leitura é sempre permitida. No modo de confirmação, um envio sem resposta em 60 s é recusado. |
| **Eco**         | *Colorir eco do dispositivo* pinta o que o dispositivo devolve; *Eco local* escreve o que foi enviado, para dispositivos sem eco. |
| **Opções**      | Ajustes da serial e o que Enter e Backspace enviam. |
| **Dispositivo** | DTR, RTS, BREAK, reconexão e tratamento de LF. |
| **Aparência**   | Fonte, cores de cada origem e idioma. |

Atalhos: `Ctrl+Shift+C`/`V` copiar e colar, `Ctrl+Shift+F` buscar,
`Ctrl+Shift+K` limpar, `Ctrl+Shift+S` salvar histórico, `Ctrl+Shift+B` BREAK,
`Ctrl+Shift+H` ajuda.

## Usar com uma IA

**Ajuda → Prompt para a IA** traz um prompt pronto que ensina a IA a trabalhar
com a porta, e o comando abaixo já com o caminho certo.

### Claude Code (MCP)

Registre o servidor uma vez e abra uma nova sessão do Claude Code com a janela
aberta:

```sh
claude mcp add --scope user owserial -- "$PWD/build/owsterm" mcp
```

| Ferramenta      | Função                                              |
|-----------------|-----------------------------------------------------|
| `serial_status` | porta, velocidade, permissão de envio               |
| `serial_send`   | envia texto ou hex e devolve a resposta             |
| `serial_read`   | lê a saída do dispositivo (com cursor)              |
| `serial_wait`   | espera uma expressão regular, por exemplo no boot   |

Outros clientes MCP podem executar o mesmo comando `owsterm mcp` via stdio.

### Linha de comando

```sh
owsterm status
owsterm send "uname -a" --expect '\$ $'
owsterm send --hex 03                 # Ctrl+C
owsterm read
owsterm wait "login:" --timeout 30000
owsterm send --json "help"            # resposta completa em JSON
```

Códigos de saída: `0` ok, `1` erro ou envio negado, `2` uso incorreto,
`3` a expressão esperada não apareceu.

## Idiomas

A interface segue o idioma do sistema. Para escolher outro, use
**Aparência → Idioma (Language)** (vale na próxima abertura) ou, para uma única
execução:

```sh
OWSERIAL_LANG=pt_BR ./build/owserialterm
```

### Adicionar um idioma

1. Crie o arquivo de tradução (espanhol neste exemplo):

   ```sh
   /usr/lib64/qt6/bin/lupdate -locations none -source-language en -target-language es \
       src cli -ts translations/owserialterm_es.ts
   ```

2. Traduza com o Qt Linguist: `linguist-qt6 translations/owserialterm_es.ts`.
3. Compile de novo. O idioma aparece sozinho no menu.

Depois de mudar textos no código, rode o mesmo comando `lupdate` para atualizar
cada arquivo. O `ctest` falha se uma tradução estiver incompleta ou perder um
marcador como `%1`.

## Como funciona

```
 teclado ──► owserialterm ──► porta serial
                  ▲  │
   socket local   │  └──► tela (QTermWidget)
                  │
   owsterm ───────┘◄── Claude Code (MCP via stdio)
```

O socket fica em `$XDG_RUNTIME_DIR/owserialterm.sock` (mude com
`OWSERIAL_SOCKET`). O protocolo é um objeto JSON por linha.

| Caminho                 | Conteúdo                                     |
|-------------------------|----------------------------------------------|
| `src/serialsession.*`   | porta serial, reconexão, histórico da saída  |
| `src/echocolorizer.*`   | cores por origem                             |
| `src/controlserver.*`   | API local e permissões de envio              |
| `src/mainwindow.*`      | interface                                    |
| `cli/owsterm.cpp`       | cliente de linha de comando e servidor MCP   |
| `translations/`         | um arquivo `.ts` por idioma                  |
| `tests/`                | testes unitários e de ponta a ponta          |

## Limitações

- Reconhecer o eco é uma heurística: se o dispositivo reescrever a linha ou
  demorar mais de 1,5 s para ecoar, o texto pode ficar sem cor.
- Se a IA enviar enquanto você está no meio de uma linha, o dispositivo recebe
  os dois misturados. Use *Confirmar* ou *Bloqueado* quando isso importar.
- Só o seu usuário acessa o socket, mas qualquer programa seu pode usá-lo, e o
  nome de quem envia é declarado pelo próprio cliente.
- Uma janela por vez atende a API.

## Licença

Usa o QTermWidget (GPL-2.0-or-later); o projeto segue a mesma licença.

## Créditos

Desenvolvido por Henrique Gravina. Feito com a ajuda do [Claude](https://claude.com/claude-code).
