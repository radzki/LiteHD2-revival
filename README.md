# LiteHD2-revival

Firmware alternativo para o receptor **Tocomsat Duplo Lite HD2**, que transforma
o aparelho em uma caixa de IPTV usando a sua própria assinatura (protocolo
Xtream Codes). A ideia é simples: esses aparelhos pararam de funcionar quando o
serviço original saiu do ar, e não precisam virar lixo eletrônico.

*English summary at the end.*

> **Estado: experimental.** A versão 3.0.6 está em
> [Releases](https://github.com/radzki/LiteHD2-revival/releases). O projeto
> foi testado em um único aparelho: a atualização pelo menu até a 3.0.3, a
> instalação por pendrive a partir do firmware original na 3.0.2, e a
> instalação por pendrive na 3.0.6. Leia a seção "Instalação" antes de gravar.

![Menu principal](docs/menu.jpg)

![TV ao vivo](docs/tv.jpg)

## O que funciona

- TV ao vivo com categorias, troca de canal com CH+/CH-
- Filmes e séries (temporadas, episódios, capas)
- O aparelho liga direto na TV ao vivo
- Tela de configuração do provedor no próprio aparelho (servidor, usuário,
  senha), ou importação por um arquivo `iptv.txt` em um pendrive
- Não precisa de servidor intermediário nem do chip SIM original
- Atualização pelo menu do aparelho, direto desta página do GitHub (HTTPS)
- Aviso de versão nova no menu principal (o aparelho verifica ao ligar e a
  cada 6 horas; nada é instalado sem você confirmar)
- Controle remoto pelo navegador do celular, sem pendrive e sem aplicativo
- Um segundo controle remoto de sua escolha (protocolo NEC), ao lado do
  original: os códigos vêm de um arquivo `remote.txt` e ficam gravados no
  aparelho
- Wi-Fi configurado por um arquivo `wifi.txt`, sem digitar a senha na tela
- `iptv.txt`, `remote.txt` e `wifi.txt` são lidos do pendrive uma única vez;
  depois disso o pendrive não é mais necessário

## O que você precisa

- Um Tocomsat Duplo Lite HD2 com o firmware original (acredito que o `LITE_HD2_1.80` seja um dos últimos)
- Uma assinatura de IPTV compatível com Xtream Codes. **Este projeto não
  fornece canais, listas nem contas.**
- Um pendrive FAT32 para a primeira instalação

## Instalação

1. Baixe `rom.bin` em [Releases](https://github.com/radzki/LiteHD2-revival/releases)
   e confira o SHA-256 com o arquivo `SHA256SUMS`.
2. Em um pendrive FAT32, crie a pasta `recovery` e copie o arquivo para
   `recovery/rom.bin`.
3. Com o aparelho desligado da tomada, conecte o pendrive e ligue. O
   carregador do aparelho mostra uma porcentagem na tela e termina, depois
   de uns cinco minutos, com "Upgrade Success, Please Reset System".
   **Se a tela ficar sem imagem e nada acontecer em meio minuto**, desligue
   da tomada, espere uns três segundos e ligue de novo; repita até a
   porcentagem aparecer. O carregador original às vezes trava ao ligar, e
   isso é mais comum depois de o aparelho ficar um tempo desligado.
4. Desligue da tomada e **retire o pendrive antes de religar**, senão o
   aparelho grava de novo a cada vez que liga. Ao religar ele abre o menu
   principal deste projeto (se ficar sem imagem, vale a mesma dica do
   passo 3).
5. Configure a rede e, em Ajuste de Sistema > Configuração de Ethernet >
   IPTV, digite servidor, usuário e senha. Ou faça tudo por arquivos: veja
   "Configuração pelo pendrive" mais abaixo.

O carregador de inicialização do aparelho não é alterado por este projeto;
ele só aceita arquivos feitos para este modelo e recusa os demais antes de
apagar qualquer coisa. Se uma versão não funcionar, o mesmo procedimento com
outro `rom.bin` regrava o aparelho. A instalação apaga as configurações e a
lista de canais de satélite do aparelho.

Depois de instalado, as próximas versões aparecem em Utilitários >
Atualização por Rede. O download leva cerca de um minuto e meio, a gravação
mais um minuto e meio, e o aparelho reinicia sozinho. Servidor, usuário e
senha são mantidos (até a 3.0.1 eles podiam ser apagados ao reiniciar; isso
foi corrigido na 3.0.2).

## Configurando o IPTV no aparelho

1. No menu principal, entre em **Ajuste de Sistema**.

   ![Menu principal com Ajuste de Sistema selecionado](docs/iptv1.jpg)

2. Abra **Configuração de Ethernet**.

   ![Ajuste de Sistema](docs/iptv2.jpg)

3. Confira a rede em **Tipo de link** (cabo ou Wi-Fi) e depois abra **IPTV**.

   ![Configuração de Ethernet](docs/iptv3.jpg)

4. Preencha **Servidor IPTV**, **Usuario** e **Senha** com os dados da sua
   assinatura. **Formato** pode ficar vazio (`m3u8`); use `ts` se o seu
   provedor pedir.

   ![Página IPTV](docs/iptv4.jpg)

5. Cada campo abre o teclado na tela. Mova com as setas e escolha com OK. A
   tecla **vermelha** alterna entre minúsculas, maiúsculas e símbolos (o `:`
   da porta está nos símbolos), a **amarela** apaga e a **azul** confirma.
   O servidor pode ser digitado como `endereco:porta`, sem `http://`.

   ![Teclado na tela](docs/iptv5.jpg)

6. Com os três campos preenchidos, volte ao menu principal e entre em
   **TV Ao Vivo**.

   ![Campos preenchidos](docs/iptv6.jpg)

Se preferir não digitar, use o arquivo `iptv.txt` descrito abaixo.

## Controle remoto pelo celular

Com o aparelho e o celular na mesma rede, abra no navegador do celular o
endereço IP do aparelho (por exemplo `http://192.168.0.50/`; o endereço
aparece na lista de aparelhos conectados do seu roteador). A página traz as
setas, OK, volume, canais, teclas coloridas e um campo para digitar texto, o
que ajuda bastante na hora de preencher servidor, usuário e senha.

A página já vem dentro do firmware. Quando há internet, o aparelho também
baixa a versão mais recente dela (`remote.html`) desta página do GitHub, junto
com a verificação de atualização, e passa a usar essa cópia até ser desligado.

O acesso usa o usuário e a senha do servidor web do aparelho (`root` / `root`
de fábrica, em Ajuste de Sistema > Configuração de Ethernet > Servidor web).
Se você trocar, informe os novos em "Type text · login" na própria página.
Qualquer pessoa na sua rede que saiba esses dados controla o aparelho.

## Limitações conhecidas

- **Use cabo de rede para filmes e séries.** O driver do adaptador Wi-Fi
  (Realtek 8188EU) do firmware original pode travar ou reiniciar o aparelho
  em reproduções longas. TV ao vivo por Wi-Fi tem funcionado bem.
- O aparelho só fala HTTP simples (sem HTTPS) com o provedor.
- A atualização por HTTPS (firmware e página do controle remoto) não valida
  o certificado do servidor: protege contra curiosos na rede, não contra um
  ataque ativo.
- Às vezes o aparelho não inicia ao ser ligado na tomada (para no carregador
  original); desligar e ligar de novo rapidamente resolve.
- Cada categoria mostra os 500 filmes ou as 300 séries mais recentes.
- Títulos aparecem sem acentos.
- A recepção por satélite foi removida dos menus.
- O segundo controle remoto precisa ser NEC, e ainda não há como o aparelho
  "aprender" as teclas sozinho: os códigos têm de ser descobertos por fora
  (veja `remote.txt`).
- Uma vez, logo depois de importar o `wifi.txt`, o aparelho travou ao sair
  da TV ao vivo e precisou ser desligado da tomada. Não se repetiu; pode ter
  sido o driver do adaptador Wi-Fi.
- O controle original não pôde ser testado nesta versão (o aparelho de teste
  não tem mais o dele). O caminho que ele usa no firmware foi exercitado com
  outro controle e se comportou como no firmware original. Se o seu controle
  original parar de responder, use o controle pelo celular e, por favor,
  abra uma issue.

## Configuração pelo pendrive

Três arquivos de texto, colocados na raiz de um pendrive FAT, configuram o
aparelho sem digitar nada na tela. Cada um é opcional. O aparelho copia o
conteúdo para a própria memória, então **o pendrive só precisa ficar
conectado uma vez**; depois pode ser retirado, e a configuração continua
valendo ao desligar e ligar.

| Arquivo | O que configura | Quando é lido |
|---|---|---|
| `iptv.txt` | servidor, usuário e senha do provedor | ao abrir TV Ao Vivo, Filmes ou Séries |
| `remote.txt` | um segundo controle remoto | ao apertar uma tecla de qualquer controle |
| `wifi.txt` | rede Wi-Fi e senha | ao apertar uma tecla de qualquer controle |

Passo a passo, para um aparelho recém-instalado:

1. Copie os arquivos que quiser para a raiz do pendrive (não deixe a pasta
   `recovery` nele, senão o aparelho grava o firmware de novo ao ligar).
2. Com o aparelho desligado, conecte o pendrive (e o adaptador Wi-Fi, se for
   usar `wifi.txt`) e ligue.
3. Quando o menu principal aparecer, aperte qualquer tecla do controle,
   inclusive a do controle novo que ainda não funciona. O aparelho procura
   os arquivos por até meio minuto. O controle novo passa a responder em
   poucos segundos; o Wi-Fi leva de dez segundos a um minuto para conectar.
4. Entre em **TV Ao Vivo** uma vez para que o `iptv.txt` seja lido.
5. Pode retirar o pendrive.

A instalação por pendrive (`recovery/rom.bin`) apaga as configurações do
aparelho, inclusive estas; basta repetir os passos acima. A atualização pelo
menu mantém tudo.

### Arquivo `iptv.txt`

```
server=http://provedor.exemplo.com:8080
username=usuario
password=senha
ext=m3u8
```

### Arquivo `remote.txt`: outro controle remoto

Serve para quem perdeu o controle original ou prefere usar outro. O controle
original continua funcionando; o segundo é aceito junto com ele.

O controle precisa usar o protocolo **NEC**, o mais comum em controles
genéricos de receptores, TV boxes e de várias marcas de TV. Controles Sony e
alguns Samsung usam outros protocolos e não servem.

```
# linhas que começam com # são comentários
id=9F
up=00
down=01
left=03
right=02
ok=1F
menu=04
exit=1C
return=09
power=0A
channel_up=44
channel_down=43
```

- Cada tecla recebe o byte de **comando** NEC que o controle envia, em
  hexadecimal, do jeito que os leitores de infravermelho costumam mostrar.
- `id` identifica o controle. É o **segundo byte de endereço** do quadro
  NEC, com a **ordem dos bits espelhada** (o chip do aparelho entrega esse
  byte na ordem em que os bits chegam). Exemplo: o controle do arquivo de
  exemplo é lido pelo aparelho como `40 9F`; o `id` é `9F`, que espelhado dá
  `F9`, o segundo byte de endereço na notação usual (o primeiro, `40`,
  espelhado dá `02`). Em um controle NEC comum o segundo byte é o inverso do
  endereço: endereço `00` tem segundo byte `FF`, e `id=FF`.
- Nomes aceitos: `up` `down` `left` `right` `ok` `return` `exit` `menu`
  `power` `volume_up` `volume_down` `mute` `channel_up` `channel_down`
  `info` `epg` `play` `pause` `stop` `rewind` `fast_forward` `previous`
  `next` `red` `green` `yellow` `blue` `subtitle` `text` `tv_radio` `record`
  `source` e os dígitos `0` a `9`. Só é preciso listar as teclas que o seu
  controle tem.
- Se o controle não tiver teclas de volume, as setas esquerda/direita fazem
  esse papel durante a TV ao vivo.
- A tecla `power` do segundo controle também tira o aparelho do modo de
  espera (ele reinicia ao acordar, como com o controle original).
- Um arquivo completo de exemplo está em [`exemplos/remote.txt`](exemplos/remote.txt).
- Para trocar de controle ou corrigir um código, edite o arquivo, conecte o
  pendrive e aperte uma tecla que ainda não esteja na lista (ou qualquer
  tecla logo depois de ligar o aparelho).

**Como descobrir os códigos do seu controle.** Qualquer leitor de
infravermelho que mostre endereço e comando NEC serve: um Arduino com um
receptor de infravermelho e a biblioteca IRremote, um Flipper Zero, ou um
celular com receptor de infravermelho. Anote o endereço (para o `id`) e o
comando de cada tecla. A conta do `id` acima foi conferida com um único
controle; se o seu não funcionar com o `id` calculado, experimente o
primeiro byte do endereço espelhado. Quem tiver acesso à porta
serial do aparelho pode usar `tools/irlearn.py`, que lê os códigos pelo
próprio receptor do aparelho. Uma tela de aprendizado na página do controle
pelo celular, que dispensaria tudo isso, ainda não existe.

### Arquivo `wifi.txt`: rede Wi-Fi

```
ssid=NomeDaSuaRede
password=SenhaDaSuaRede
```

- Para uma rede aberta, deixe só a linha `ssid=`.
- É preciso um adaptador Wi-Fi USB que o firmware original reconheça
  (Realtek RTL8188EU ou MediaTek MT7601U; só o RTL8188EU foi testado). **Sem
  adaptador conectado o arquivo é ignorado**, para o aparelho não largar o
  cabo de rede à toa.
- O aparelho muda o tipo de conexão para Wi-Fi, guarda a rede e conecta. Nas
  próximas vezes ele conecta sozinho ao ligar.
- Redes WPA/WPA2 com senha de 8 a 63 caracteres; nome de rede com até 32.
- Para voltar ao cabo: Ajuste de Sistema > Configuração de Ethernet > Tipo
  de link > Cabo de Rede.
- A senha fica guardada no aparelho sem criptografia (como quando é digitada
  no menu), e o firmware original a escreve na porta serial de depuração.
  Apague o `wifi.txt` do pendrive depois de usar.

## Como é feito

O firmware original não é substituído: é modificado. `tools/patch_fw.py`
aplica as alterações sobre uma cópia da memória flash do aparelho, e
`inbox/xt.c` é um pequeno programa em C que roda dentro do firmware e traduz
os pedidos da interface original para a API do provedor.

```
# tradutor (precisa de clang com alvo mipsel, pyelftools, capstone)
cd inbox && INBOX_DEFS=-DXT_RELEASE INBOX_OUT=xt_release ./build.sh xt 8824e918

# cliente HTTPS (BearSSL em ../third_party/bearssl e um GCC mipsel, por
# exemplo o da Bootlin, em ../third_party/toolchain; veja build_tls.sh).
# A página web/remote.html é embutida aqui.
./build_tls.sh && cd ..

# imagem (precisa do programa 7z instalado: o módulo do kernel passou a ser
# alterado e só cabe de volta no lugar dele com o compressor do 7-Zip)
python3 tools/patch_fw.py dump.bin saida.bin --host 127.0.0.1 \
    --update-url https://github.com/radzki/LiteHD2-revival/releases/latest/download/fw.json \
    --quiet --menu --keep-settings --settings-guard --blank-user-data --autolive --trim-settings \
    --translator inbox/build/xt_release.bin --iptv-settings \
    --free-kartina --tls inbox/build/tls.bin --remote-import --version N.NN
python3 tools/lth.py usb saida.bin rom.bin
```

O segundo controle remoto, o `remote.txt` e o `wifi.txt` estão em
`inbox/tls.c` (funções `ir_check`, `rc_import` e `wifi_import`).
`--remote-import` troca três instruções do driver de infravermelho do kernel
para que o teste de identificação do controle passe por `ir_check`.

## Aviso

Use por sua conta e risco. Gravar firmware pode inutilizar o aparelho. O
projeto não tem relação com a Tocomsat nem com qualquer provedor de IPTV, e
você é responsável pelo conteúdo que acessa e pela conformidade do
equipamento com as regras do seu país.

---

## English

Alternative firmware for the Tocomsat Duplo Lite HD2 satellite receiver
(Sunplus SPHE1506, eCos). It patches the stock `LITE_HD2_1.80` firmware so
the box works as an IPTV client for your own Xtream Codes subscription: live
TV, films and series, provider settings typed on the box or imported from a
thumb drive, no intermediate server and no SIM card. No channels or accounts
are provided. Updates are fetched from this repository's releases over HTTPS by a small
BearSSL client added to the firmware. The box checks for a newer release by itself and says so on the main menu;
nothing is installed without confirmation. A phone remote page is served by the box itself
(open the box's IP address in a browser; no thumb drive, no app); it is built into the firmware and
refreshed from this repository's releases. Since 3.0.6 three optional text files in the
root of a thumb drive are imported once and kept in the box's own flash: `iptv.txt`
(provider), `remote.txt` (a second NEC remote next to the original one, including
stand-by wake) and `wifi.txt` (Wi-Fi network and password). Experimental: tested on one
box only (menu update up to 3.0.3; thumb-drive install from stock firmware on 3.0.2 and
on 3.0.6).
Use at your own risk.
