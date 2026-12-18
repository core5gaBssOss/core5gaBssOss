{{/*
The NF's config: the generated files/capif.json with values `configOverrides` merged over it
(ADR-0513). Rendered into the ConfigMap; its checksum restarts the pod when it changes.
*/}}
{{- define "capif.config" -}}
{{- mustMergeOverwrite (.Files.Get "files/capif.json" | fromJson) (deepCopy .Values.configOverrides) | toPrettyJson -}}
{{- end -}}
