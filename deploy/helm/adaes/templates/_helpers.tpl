{{/*
The NF's config: the generated files/adaes.json with values `configOverrides` merged over it
(ADR-0513). Rendered into the ConfigMap; its checksum restarts the pod when it changes.
*/}}
{{- define "adaes.config" -}}
{{- mustMergeOverwrite (.Files.Get "files/adaes.json" | fromJson) (deepCopy .Values.configOverrides) | toPrettyJson -}}
{{- end -}}
