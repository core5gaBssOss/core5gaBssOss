{{/*
The NF's config: the generated files/ddnmf.json with values `configOverrides` merged over it
(ADR-0513). Rendered into the ConfigMap; its checksum restarts the pod when it changes.
*/}}
{{- define "ddnmf.config" -}}
{{- mustMergeOverwrite (.Files.Get "files/ddnmf.json" | fromJson) (deepCopy .Values.configOverrides) | toPrettyJson -}}
{{- end -}}
