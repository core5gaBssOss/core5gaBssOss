{{/*
The NF's config: the generated files/smsc.json with values `configOverrides` merged over it
(ADR-0513). Rendered into the ConfigMap; its checksum restarts the pod when it changes.
*/}}
{{- define "smsc.config" -}}
{{- mustMergeOverwrite (.Files.Get "files/smsc.json" | fromJson) (deepCopy .Values.configOverrides) | toPrettyJson -}}
{{- end -}}
