{{/*
The NF's config: the generated files/msggw.json with values `configOverrides` merged over it
(ADR-0513). Rendered into the ConfigMap; its checksum restarts the pod when it changes.
*/}}
{{- define "msggw.config" -}}
{{- mustMergeOverwrite (.Files.Get "files/msggw.json" | fromJson) (deepCopy .Values.configOverrides) | toPrettyJson -}}
{{- end -}}
