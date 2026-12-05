# LiteHD2-revival

Firmware alternativo para o receptor **Tocomsat Duplo Lite HD2**, que transforma
o aparelho em uma caixa de IPTV usando a sua própria assinatura (protocolo
Xtream Codes). A ideia é simples: esses aparelhos pararam de funcionar quando o
serviço original saiu do ar, e não precisam virar lixo eletrônico.

*English summary at the end.*

> **Estado: experimental.** A versão 3.0.3 está em
> [Releases](https://github.com/radzki/LiteHD2-revival/releases). O projeto
> foi testado em um único aparelho: a atualização pelo menu em todas as
> versões, e a instalação por pendrive a partir do firmware original na
> 3.0.2. Leia a seção "Instalação" antes de gravar.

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
   IPTV, digite servidor, usuário e senha (ou use o `iptv.txt`).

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

## Arquivo `iptv.txt`

```
server=http://provedor.exemplo.com:8080
username=usuario
password=senha
ext=m3u8
```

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

# imagem
python3 tools/patch_fw.py dump.bin saida.bin --host 127.0.0.1 \
    --update-url https://github.com/radzki/LiteHD2-revival/releases/latest/download/fw.json \
    --quiet --menu --keep-settings --settings-guard --blank-user-data --autolive --trim-settings \
    --translator inbox/build/xt_release.bin --iptv-settings \
    --free-kartina --tls inbox/build/tls.bin --version N.NN
python3 tools/lth.py usb saida.bin rom.bin
```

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
refreshed from this repository's releases. Experimental: tested on one box only
(menu update on every version; thumb-drive install from stock firmware on 3.0.2).
Use at your own risk.
