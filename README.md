# VeyAmux com NVIDIA DLSS e VFG

Este fork do [VeyAmux](https://github.com/8BiTw0LF/VeyAmux) adiciona suporte a DLSS Super Resolution e à geração de quadros via NVIDIA VFG no Linux.

Todos os testes foram feitos em placas da série GeForce RTX 30. Em teoria, esses recursos também podem funcionar em outras séries RTX, mas isso ainda não foi verificado.

[Licença](LICENSE) · [Créditos e avisos de terceiros](THIRD_PARTY_NOTICES_LINUX.md)

## Atualizações

Baixe o AppImage da [release mais recente deste fork](https://github.com/Nolfad/VeyAmux/releases/latest).
O aplicativo instalado continua apontando para este repositório, sem substituir a versão original do VeyAmux.
As configurações NVIDIA existentes são preservadas: DLSS e VFG ficam disponíveis junto das novas opções de geração
de quadros do VeyAmux (incluindo MihawkGen). O modo AFMF usa um identificador diferente do NVIDIA VFG.

A sincronização agendada acompanha as releases estáveis do projeto original. Uma execução manual pode incluir
alterações ainda não lançadas no upstream. O CI testa e empacota antes de avançar o fork e publicar.
Conflitos reais de código ou mudanças na infraestrutura de publicação aguardam revisão: a primeira falha informa
os arquivos pendentes, e novas execuções agendadas do mesmo par de commits mostram a revisão pendente sem repetir
o alerta. Alterações novas e execuções manuais são verificadas novamente.
